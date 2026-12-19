#include "terminal.h"
#include "bridge.h"
#include "ble.h"
#include "app.h"
#include "audio.h"
#include "voice.h"
#include "config.h"
#include "gps.h"
#include "net.h"
#include "hopseq.h"
#include "radio.h"
#include "settings.h"
#include "pos.h"
#include "survey.h"
#include <math.h>
#include "timebase.h"
#include "timesrc.h"
#include <stdarg.h>

namespace terminal {

// The terminal talks to USB serial and, with `set ble on`, to a Bluetooth LE client:
// output goes to both, input is read from both.
class TermIO : public Stream {
 public:
  size_t write(uint8_t c) override {
    Serial.write(c);
    ble::write(&c, 1);
    return 1;
  }
  size_t write(const uint8_t* b, size_t n) override {
    Serial.write(b, n);
    ble::write(b, n);
    return n;
  }
  int available() override { return Serial.available() + ble::available(); }
  int read() override {
    int c = Serial.read();
    return c >= 0 ? c : ble::read();
  }
  int peek() override { return Serial.peek(); }
  void flush() override { Serial.flush(); }
};
static TermIO Term;

Print& out() { return Term; }

enum class Mode { Command, Text };
static Mode s_mode = Mode::Command;
static char s_line[256];
static size_t s_len = 0;
static bool s_lastWasCR = false;
static volatile uint32_t s_lastInputMs = 0;

uint32_t lastInputMs() { return s_lastInputMs; }

static const char* prompt() { return s_mode == Mode::Text ? "text> " : "> "; }

static void showPrompt() {
  if (g_settings.bridge) return;  // bridge mode: no prompt, no echo
  Term.print(prompt());
  Term.write((const uint8_t*)s_line, s_len);
}

void printAsync(const char* fmt, ...) {
  char buf[320];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (!g_settings.bridge) Term.print("\r\x1b[K");  // clear the current input line
  Term.print(buf);
  Term.print("\r\n");
  showPrompt();
}

void printMessage(const char* call, uint8_t src, const char* text) {
  printAsync("[%s/%u] %s", call, src, text);
}

static void help() {
  Term.print(
      "Commands:\r\n"
      "  help                 this list\r\n"
      "  status               settings, radio and time status\r\n"
      "  gps                  GPS time, fix, satellites, PPS\r\n"
      "  text                 enter text mode (type exit to leave)\r\n"
      "  test on|off          test mode: send a ping every interval, log what is heard\r\n"
      "  stats [reset]        per-node packet counts, loss, RSSI, time error\r\n"
      "  who                  nodes on the net: call, address, slot, last heard, distance\r\n"
      "  rejoin               drop this node's time and net, listen ~2 min, join the net heard\r\n"
      "  scout                listen on the acquisition channel now for other nets (17 s)\r\n"
      "  pos                  my position and every position report heard (distance, bearing)\r\n"
      "  scan [all|reset]     idle-time channel survey: busy channels, other LoRa nets\r\n"
      "  survey on [s] [chan] drive survey: noise on every channel + GPS position as CSV (stops TX)\r\n"
      "  survey off           end the drive survey, back on the net\r\n"
      "  audio                mic level, PTT and audio test status\r\n"
      "  audio loop on|off|ptt|codec  mic to speaker: always, off, while PTT held, or through Codec2\r\n"
      "  audio tone on|off    1 kHz test tone on the audio output\r\n"
      "  audio meter on|off   print the mic level twice a second\r\n"
      "  audio mic left|right I2S channel for the mic (L/R pin to GND = left)\r\n"
      "  audio gain <dB>      output level for tone and loopback, -40 to 30 (saved)\r\n"
      "  audio micgain <dB>   mic gain before Codec2, -10 to 30 (saved, default 12)\r\n"
      "  set                  show all settings\r\n"
      "  set call <CALL>      net call sign (all nodes in a net must match)\r\n"
      "  set group <CALL>|off orthogonal nets: shared group call seeds the hops (off = independent)\r\n"
      "  set netnum <0-9>     orthogonal nets: this net's number in the group (each net its own)\r\n"
      "  set band <band>      915 (Part 15, default) | 33cm | 70cm (Part 97 amateur, needs mycall)\r\n"
      "  set mycall <CALL>    this node's own call sign, 1-8 chars, e.g. KD2ABC-7 (unique)\r\n"
      "  set netmode <mode>   managed (net manager assigns slots) | static (slot = id)\r\n"
      "  set listen <s>       seconds to listen for a manager before starting a net\r\n"
      "  set n <2-256>        starting N if this node starts the net (static: N for all)\r\n"
      "  set id <0..N-1>      static mode only: node ID = slot (unique per node)\r\n"
      "  set hop on|off       TDMA + frequency hopping (needs time auto or gps)\r\n"
      "  set ch <0-126>       fixed channel when hop is off, and time acquisition channel\r\n"
      "  set power <dBm>      maximum TX power, 2..17 (SX1276) or -9..22 (SX1262)\r\n"
      "  set interval <ms>    test ping interval when hop is off (200-60000)\r\n"
      "  set time <mode>      auto (GPS, else follow or be the time source) | gps | local\r\n"
      "  set gps <rx> [tx] [pps]  GPS pins (rx = pin wired to GPS TX); reboot to apply\r\n"
      "  set voice on|off     PTT sends Codec2 voice to the net\r\n"
      "  set codec <rate>     Codec2 bit rate: 2400 (default), 1600 or 1200\r\n"
      "  set stationid <how>  ham bands: both (CW + RTTY, default) | cw | fsk | lora (packet only)\r\n"
      "  set idfreq <MHz>     CW/RTTY ID frequency, or 'default' (the fixed channel)\r\n"
      "  set posint <s>       position report at least every s seconds (10-3600, 0 = off)\r\n"
      "  set posecho <how>    received reports on the terminal: line | csv | off\r\n"
      "  set retries <n>      resend an unacknowledged text up to n times (0-5, default 2)\r\n"
      "  set apc on|off       adaptive TX power: just enough for the farthest node (default on)\r\n"
      "  set apcmargin <dB>   adaptive power: margin above sensitivity, 5-40 (default 15)\r\n"
      "  set powersave on|off balloon/tracker: radio sleeps in unneeded slots, CPU 80 MHz, OLED off,\r\n"
      "                       GPS power save mode (not in time mode gps)\r\n"
      "  set freq <MHz>|hop   ham bands: TDMA on one channel (the home channel), no hopping; hop = back\r\n"
      "  set netmove on|off   fixed frequency: manager may move the net to a quieter channel (default on)\r\n"
      "  set monitor on|off   also show @CALL texts addressed to other nodes (default off)\r\n"
      "  set bridge on|off    USB serial talks to a Pi bridge program ($FHB lines, no echo or prompt)\r\n"
      "  set ble on|off       Bluetooth LE terminal (phone page, BLE serial apps); reboot to apply\r\n"
      "  set lightsleep on|off with powersave: ESP32 light sleep in those slots (not in time mode gps;\r\n"
      "                       waits 2 min after boot or typing; USB terminal may drop, reboot to reach it)\r\n"
      "  set bw 125|62.5      LoRa bandwidth; 62.5 needs sf 5 (every node the same)\r\n"
      "  set base70 <MHz>     70cm: first of the 10 channels (default 433.1)\r\n"
      "  set sf 7|6|5         spreading factor, same on every node (6/5: SX1262 only, shorter range)\r\n"
      "  set block <MHz>[-<MHz>]  leave channels of a known transmitter out of the hop set (clear = none)\r\n"
      "  set unblock <MHz>[-<MHz>]  put them back\r\n"
      "  set hopadapt on|off  manager skips busy channels in the hop set (default on)\r\n"
      "  set hopbusy <pct>    skip a channel busy in this % of quiet slots, 5-90 (default 20)\r\n"
      "  set lbt <dBm>|off    listen before talk: skip own slot if the channel is above dBm (default -90)\r\n"
      "  set survey on|off    measure idle channels for the scan report (default on)\r\n"
      "  set pos <lat> <lon> [alt_m]  fixed position (no GPS), or: set pos gps\r\n"
      "  pinscan              find which GPIO a signal (e.g. GPS TX) is wired to\r\n"
      "  reboot               restart the board\r\n"
      "Settings are saved automatically.\r\n");
}

// Whole-string integer parse: "8x" or "abc" are rejected instead of read as 8 or 0.
static bool parseNum(const char* s, long lo, long hi, long& out) {
  char* end = nullptr;
  long v = strtol(s, &end, 10);
  if (end == s || *end != 0 || v < lo || v > hi) return false;
  out = v;
  return true;
}

// Blocked channels as frequencies (70cm: each frequency once).
static void printBlocks() {
  Term.print("  block    ");
  bool seen[CH_COUNT] = {};
  int shown = 0;
  for (int c = 0; c < CH_COUNT; c++) {
    if (!((g_settings.blockMask[c >> 3] >> (c & 7)) & 1)) continue;
    int f = g_settings.band == Band::Ham70 ? c % CH70_COUNT : c;
    if (seen[f]) continue;
    seen[f] = true;
    Term.printf(" %.1f", radio::channelMHz((uint8_t)c));
    shown++;
  }
  Term.print(shown ? " MHz (left out of the hop set by the manager)\r\n" : " none\r\n");
}

static void showSettings() {
  bool stat = g_settings.netMode == NetMode::Static;
  Term.printf("  call      %s\r\n", g_settings.call);
  if (g_settings.hopGroup[0])
    Term.printf("  group     %s, netnum %u (orthogonal%s)\r\n", g_settings.hopGroup, g_settings.netNum,
                  g_settings.band == Band::Ham70 ? "; ignored on 70cm" : "");
  else
    Term.print("  group     off (independent hopping from the net call)\r\n");
  Term.printf("  mycall    %s\r\n", g_settings.name);
  Term.printf("  band      %s\r\n", bandName(g_settings.band));
  Term.printf("  netmode   %s\r\n", stat ? "static" : "managed");
  Term.printf("  listen    %u s%s\r\n", g_settings.listenSec, stat ? " (managed mode only)" : "");
  Term.printf("  n         %u%s\r\n", g_settings.slots, stat ? "" : " (used if this node starts the net)");
  Term.printf("  id        %u%s\r\n", g_settings.nodeId, stat ? "" : " (static mode only)");
  Term.printf("  hop       %s\r\n", g_settings.hop ? "on" : "off");
  Term.printf("  ch        %u\r\n", g_settings.channel);
  Term.printf("  power     %d dBm max, adaptive %s (margin %u dB)\r\n", g_settings.powerDbm, g_settings.apc ? "on" : "off",
                g_settings.apcMarginDb);
  Term.printf("  interval  %u ms\r\n", g_settings.testIntervalMs);
  Term.printf("  time      %s\r\n", timeModeName(g_settings.timeMode));
  Term.printf("  voice     %s, codec %u\r\n", g_settings.voiceOn ? "on" : "off", g_settings.voiceBitrate);
  Term.printf("  monitor   %s (texts addressed to other nodes)\r\n", g_settings.monitor ? "on" : "off");
  Term.printf("  ble       %s%s\r\n", g_settings.ble ? "on" : "off", g_settings.ble != ble::running() ? " (reboot to apply)" : "");
  if (g_settings.posFixed)
    Term.printf("  pos       fixed %.6f %.6f, %.0f m\r\n", g_settings.posLatE7 / 1e7, g_settings.posLonE7 / 1e7, g_settings.posAltCm / 100.0);
  else
    Term.print("  pos       from GPS\r\n");
  Term.printf("  posint    %u s%s, posecho %s\r\n", g_settings.posIntervalSec, g_settings.posIntervalSec ? "" : " (off)",
                g_settings.posEcho == 0 ? "off" : g_settings.posEcho == 1 ? "line" : "csv");
  Term.printf("  retries   %u (text resends without ACK)\r\n", g_settings.textRetries);
  if (g_settings.fixedFreq)
    Term.printf("  freq      %.3f MHz fixed (home channel), netmove %s%s\r\n", radio::channelMHz(g_settings.channel),
                  g_settings.netMove ? "on" : "off", bandIsHam(g_settings.band) ? "" : " (ignored on 915: hopping)");
  else
    Term.print("  freq      hop\r\n");
  Term.printf("  sf        %u, bw %.1f kHz, powersave %s, lightsleep %s\r\n", g_settings.sf, loraBwKHz(),
                g_settings.powerSave ? "on" : "off", g_settings.lightSleep ? "on" : "off");
  Term.printf("  base70    %.3f MHz (70cm channels %.1f-%.1f)\r\n", ch70BaseMHz(), ch70BaseMHz(),
                ch70BaseMHz() + CH_STEP_MHZ * (CH70_COUNT - 1));
  printBlocks();
  Term.printf("  hopadapt  %s, hopbusy %u%%\r\n", g_settings.hopAdapt ? "on" : "off", g_settings.hopBusyPct);
  if (g_settings.lbtDbm) Term.printf("  lbt       %d dBm, survey %s\r\n", g_settings.lbtDbm, g_settings.survey ? "on" : "off");
  else Term.printf("  lbt       off, survey %s\r\n", g_settings.survey ? "on" : "off");
  Term.printf("  stationid %s, idfreq %.3f MHz%s\r\n", stationIdName(g_settings.stationId), idFreqMHz(),
                bandIsHam(g_settings.band) ? "" : " (amateur bands only)");
  Term.printf("  gps       rx %d, tx %d, pps %d  (-1 = not wired)\r\n", g_settings.gpsRx, g_settings.gpsTx,
                g_settings.gpsPps);
}

// "none", "-" or "-1" mean not wired.
static bool parsePin(const char* s, bool allowNone, int& out) {
  if (!strcasecmp(s, "none") || !strcmp(s, "-") || !strcmp(s, "-1")) {
    if (!allowNone) return false;
    out = -1;
    return true;
  }
  long v;
  if (!parseNum(s, 0, 48, v)) return false;
  out = (int)v;
  return true;
}

static void cmdSetGps(const char* rx, const char* tx, const char* pps, bool extra) {
  if (!rx || extra) {
    Term.print("usage: set gps <rx> [tx] [pps]   pins on the ESP32; tx and pps can be none\r\n"
                 "  rx = pin wired to the GPS TX, tx = pin wired to the GPS RX\r\n");
    return;
  }
  int r, t = g_settings.gpsTx, p = g_settings.gpsPps;
  if (!parsePin(rx, false, r) || (tx && !parsePin(tx, true, t)) || (pps && !parsePin(pps, true, p))) {
    Term.print("pins must be GPIO numbers 0-48 (tx and pps can be none)\r\n");
    return;
  }
  const int pins[3] = {r, t, p};
  const char* names[3] = {"rx", "tx", "pps"};
  for (int i = 0; i < 3; i++) {
    const char* use = pinUse(pins[i]);
    if (use) {
      Term.printf("GPIO%d is used for %s on this board; pick another pin for gps %s\r\n", pins[i], use, names[i]);
      return;
    }
    for (int j = 0; j < i; j++) {
      if (pins[i] >= 0 && pins[i] == pins[j]) {
        Term.printf("gps %s and %s can't share GPIO%d\r\n", names[j], names[i], pins[i]);
        return;
      }
    }
  }
  g_settings.gpsRx = (int8_t)r;
  g_settings.gpsTx = (int8_t)t;
  g_settings.gpsPps = (int8_t)p;
  settingsSave();
  Term.printf("GPS pins: rx %d, tx %d, pps %d. Saved; type reboot to use them.\r\n", r, t, p);
}

static void cmdSet(char* key, char* val, bool extra) {
  if (!key) {
    showSettings();
    return;
  }
  if (!val) {
    Term.print("usage: set <call|mycall|band|netmode|listen|id|n|hop|ch|power|interval|time|gps|voice|codec> <value>  (set alone lists them)\r\n");
    return;
  }
  if (extra) {
    Term.printf("too many words: set %s takes one value with no spaces\r\n", key);
    return;
  }
  bool isStatic = g_settings.netMode == NetMode::Static;
  bool rejoin = false;  // change affects the schedule or our identity
  if (!strcasecmp(key, "call")) {
    size_t n = strlen(val);
    if (n < 1 || n > 10) {
      Term.print("call sign must be 1-10 characters\r\n");
      return;
    }
    for (char* p = val; *p; p++) *p = toupper(*p);
    strlcpy(g_settings.call, val, sizeof(g_settings.call));
    recomputeNetTag();
    rejoin = true;
  } else if (!strcasecmp(key, "group")) {
    if (!strcasecmp(val, "off")) {
      g_settings.hopGroup[0] = 0;
    } else {
      size_t n = strlen(val);
      if (n < 1 || n > 10) {
        Term.print("group call must be 1-10 characters, or off\r\n");
        return;
      }
      for (char* p = val; *p; p++) *p = toupper(*p);
      strlcpy(g_settings.hopGroup, val, sizeof(g_settings.hopGroup));
    }
    recomputeNetTag();
    rejoin = true;
    if (!g_settings.hopGroup[0]) Term.printf("Independent hopping from the net call %s\r\n", g_settings.call);
    else if (g_settings.band == Band::Ham70) Term.print("70cm has only 10 channels: group is saved but ignored there\r\n");
    else Term.printf("Orthogonal: hops from group %s, net number %u (every node of this net needs the same group and netnum)\r\n",
                       g_settings.hopGroup, g_settings.netNum);
  } else if (!strcasecmp(key, "netnum")) {
    long v;
    if (!parseNum(val, 0, 9, v)) {
      Term.print("netnum must be 0-9 (each net of the group its own)\r\n");
      return;
    }
    g_settings.netNum = (uint8_t)v;
    rejoin = true;
  } else if (!strcasecmp(key, "id")) {
    long v;
    if (!parseNum(val, 0, 254, v)) {
      Term.print("id must be a number 0-254\r\n");
      return;
    }
    g_settings.nodeId = (uint8_t)v;
    if (!isStatic) Term.print("note: id is only used in static mode; the net manager assigns addresses\r\n");
    else if (v >= g_settings.slots) Term.printf("note: id must be below N (%u) to get a slot\r\n", g_settings.slots);
    rejoin = isStatic;
  } else if (!strcasecmp(key, "mycall") || !strcasecmp(key, "name")) {
    size_t n = strlen(val);
    if (n < 1 || n > 8) {
      Term.print("mycall must be 1-8 characters, e.g. KD2ABC or KD2ABC-7\r\n");
      return;
    }
    for (const char* p = val; *p; p++) {
      if (*p < 33 || *p > 126) {
        Term.print("mycall can use letters, digits and symbols only\r\n");
        return;
      }
    }
    strlcpy(g_settings.name, val, sizeof(g_settings.name));
    for (char* q = g_settings.name; *q; q++) *q = toupper(*q);
    net::nameChanged();  // manager renames itself in place; a member rejoins with the new name
    if (bandIsHam(g_settings.band) && !looksLikeCall(g_settings.name))
      Term.printf("note: %s doesn't look like a call sign (e.g. W6MRR or KD2ABC-7); on %s this node won't transmit\r\n",
                    g_settings.name, bandName(g_settings.band));
  } else if (!strcasecmp(key, "netmode")) {
    if (!strcasecmp(val, "managed")) g_settings.netMode = NetMode::Managed;
    else if (!strcasecmp(val, "static")) g_settings.netMode = NetMode::Static;
    else {
      Term.print("usage: set netmode managed|static\r\n");
      return;
    }
    rejoin = true;
  } else if (!strcasecmp(key, "listen")) {
    long v;
    if (!parseNum(val, 2, 600, v)) {
      Term.print("listen must be a number 2-600 (seconds)\r\n");
      return;
    }
    g_settings.listenSec = (uint16_t)v;
  } else if (!strcasecmp(key, "n")) {
    long v;
    if (!parseNum(val, 2, 256, v)) {
      Term.print("n must be a number 2-256\r\n");
      return;
    }
    g_settings.slots = (uint16_t)v;
    if (!isStatic)
      Term.print("note: in managed mode this is the starting N if this node starts the net; "
                   "the manager sets N for everyone\r\n");
    else if (g_settings.nodeId >= v)
      Term.printf("note: this node's id %u is not below N, it won't transmit\r\n", g_settings.nodeId);
    rejoin = isStatic;
  } else if (!strcasecmp(key, "freq")) {
    if (!strcasecmp(val, "hop")) {
      g_settings.fixedFreq = false;
      Term.print("Hopping again (every node of the net must match)\r\n");
    } else {
      if (!bandIsHam(g_settings.band)) {
        Term.print("915 (Part 15.247) must hop: set band 33cm or 70cm first\r\n");
        return;
      }
      float mhz = atof(val);
      int cnt = fixedChannelCount();
      float base = radio::channelMHz(0);
      int ch = (int)lroundf((mhz - base) / CH_STEP_MHZ);
      if (ch < 0 || ch >= cnt || fabsf(base + CH_STEP_MHZ * ch - mhz) > 0.05f) {
        Term.printf("frequency must be one of the channels %.3f-%.3f MHz in 0.2 MHz steps (or hop)\r\n", base,
                      base + CH_STEP_MHZ * (cnt - 1));
        return;
      }
      if (!radio::setChannel((uint8_t)ch)) return;
      g_settings.channel = (uint8_t)ch;
      g_settings.fixedFreq = true;
      Term.printf("Fixed-frequency TDMA on %.3f MHz (home channel). Every node of the net must use the same "
                    "set freq. Net moves %s.\r\n",
                    radio::channelMHz((uint8_t)ch), g_settings.netMove ? "on (set netmove off to stay put)" : "off");
    }
    rejoin = true;
  } else if (!strcasecmp(key, "monitor")) {
    if (!strcasecmp(val, "on")) g_settings.monitor = true;
    else if (!strcasecmp(val, "off")) g_settings.monitor = false;
    else {
      Term.print("usage: set monitor on|off\r\n");
      return;
    }
    Term.printf("Texts addressed to other nodes (@CALL): %s\r\n", g_settings.monitor ? "shown" : "hidden");
  } else if (!strcasecmp(key, "netmove")) {
    if (!strcasecmp(val, "on")) g_settings.netMove = true;
    else if (!strcasecmp(val, "off")) g_settings.netMove = false;
    else {
      Term.print("usage: set netmove on|off\r\n");
      return;
    }
  } else if (!strcasecmp(key, "hop")) {
    if (!strcasecmp(val, "on")) g_settings.hop = true;
    else if (!strcasecmp(val, "off")) g_settings.hop = false;
    else {
      Term.print("usage: set hop on|off\r\n");
      return;
    }
    rejoin = true;
  } else if (!strcasecmp(key, "ch")) {
    long v;
    if (!parseNum(val, 0, CH_COUNT - 1, v) || !radio::setChannel((uint8_t)v)) {
      Term.print("channel must be a number 0-126\r\n");
      return;
    }
    g_settings.channel = (uint8_t)v;
  } else if (!strcasecmp(key, "power")) {
    long v;
    if (!parseNum(val, LORA_POWER_MIN, LORA_POWER_MAX, v) || !radio::setPower((int8_t)v)) {
      Term.printf("power must be %d to %d dBm on this radio (%s)\r\n", LORA_POWER_MIN, LORA_POWER_MAX,
#ifdef RADIO_SX1262
                    "SX1262");
#else
                    "SX1276/78: its PA_BOOST output can't go below 2 dBm");
#endif
      return;
    }
    g_settings.powerDbm = (int8_t)v;
  } else if (!strcasecmp(key, "interval")) {
    long v;
    if (!parseNum(val, 200, 60000, v)) {
      Term.print("interval must be 200-60000 ms\r\n");
      return;
    }
    g_settings.testIntervalMs = (uint16_t)v;
  } else if (!strcasecmp(key, "voice")) {
    if (!strcasecmp(val, "on")) g_settings.voiceOn = true;
    else if (!strcasecmp(val, "off")) g_settings.voiceOn = false;
    else {
      Term.print("voice must be on or off\r\n");
      return;
    }
  } else if (!strcasecmp(key, "codec")) {
    long v;
    if (!parseNum(val, 1200, 3200, v) || (v != 2400 && v != 1600 && v != 1200)) {
      Term.print("codec must be 2400, 1600 or 1200 (3200 doesn't fit a 120 ms slot)\r\n");
      return;
    }
    if (!voice::setMode((int)v)) {
      Term.print("can't change the codec now (talking, or no audio on this board)\r\n");
      return;
    }
    g_settings.voiceBitrate = (uint16_t)v;
  } else if (!strcasecmp(key, "stationid")) {
    StationId m;
    if (!parseStationId(val, m)) {
      Term.print("stationid must be both, cw, fsk or lora\r\n");
      return;
    }
    g_settings.stationId = m;
    if (m != StationId::Lora)
      Term.printf("ID: DE %s by %s on %.3f MHz, every 9 min while transmitting and 20 s after the last transmission\r\n",
                    g_settings.name, m == StationId::Cw ? "CW" : m == StationId::Fsk ? "RTTY" : "CW then RTTY", idFreqMHz());
  } else if (!strcasecmp(key, "posint")) {
    long v;
    if (!parseNum(val, 0, 3600, v) || (v > 0 && v < 10)) {
      Term.print("posint must be 0 (off) or 10-3600 seconds\r\n");
      return;
    }
    g_settings.posIntervalSec = (uint16_t)v;
  } else if (!strcasecmp(key, "apc")) {
    if (!strcasecmp(val, "on")) g_settings.apc = true;
    else if (!strcasecmp(val, "off")) g_settings.apc = false;
    else {
      Term.print("usage: set apc on|off\r\n");
      return;
    }
  } else if (!strcasecmp(key, "apcmargin")) {
    long v;
    if (!parseNum(val, 5, 40, v)) {
      Term.print("apcmargin must be 5-40 dB\r\n");
      return;
    }
    g_settings.apcMarginDb = (uint8_t)v;
  } else if (!strcasecmp(key, "powersave")) {
    if (!strcasecmp(val, "on")) g_settings.powerSave = true;
    else if (!strcasecmp(val, "off")) g_settings.powerSave = false;
    else {
      Term.print("usage: set powersave on|off\r\n");
      return;
    }
    if (g_settings.powerSave)
      Term.printf("Power save on: radio listens only when needed, display off%s\r\n",
                    g_settings.voiceOn ? " (CPU stays at 240 MHz while voice is on: set voice off for 80 MHz)" : ", CPU 80 MHz");
  } else if (!strcasecmp(key, "bridge")) {
    if (!strcasecmp(val, "on")) g_settings.bridge = true;
    else if (!strcasecmp(val, "off")) g_settings.bridge = false;
    else {
      Term.print("usage: set bridge on|off\r\n");
      return;
    }
    Term.print(g_settings.bridge ? "Bridge mode on: $FHB lines for the Pi, no echo or prompt (set bridge off to leave)\r\n"
                                   : "Bridge mode off\r\n");
  } else if (!strcasecmp(key, "ble")) {
    if (!strcasecmp(val, "on")) g_settings.ble = true;
    else if (!strcasecmp(val, "off")) g_settings.ble = false;
    else {
      Term.print("usage: set ble on|off\r\n");
      return;
    }
    Term.printf("Bluetooth terminal %s: reboot to apply%s\r\n", g_settings.ble ? "on" : "off",
                g_settings.ble ? ". The node then shows up as FH-<mycall> (no pairing PIN)" : "");
  } else if (!strcasecmp(key, "lightsleep")) {
    if (!strcasecmp(val, "on")) g_settings.lightSleep = true;
    else if (!strcasecmp(val, "off")) g_settings.lightSleep = false;
    else {
      Term.print("usage: set lightsleep on|off\r\n");
      return;
    }
    if (g_settings.lightSleep) {
      Term.print("Light sleep on: the ESP32 sleeps in slots where the radio is off, starting 2 min after the\r\n"
                   "last thing typed (and 2 min after boot). The USB terminal may stop answering then:\r\n"
                   "reboot and type set lightsleep off within 2 min to turn it off.\r\n");
      if (!g_settings.powerSave) Term.print("It needs set powersave on as well.\r\n");
      if (g_settings.timeMode == TimeMode::Gps) Term.print("Not used in time mode gps (the PPS timing needs the CPU awake).\r\n");
    }
  } else if (!strcasecmp(key, "sf")) {
    long v;
    if (!parseNum(val, 5, 7, v) || !radio::setSpreadingFactor((uint8_t)v)) {
#ifdef RADIO_SX1262
      Term.print("sf must be 7 (default), 6 or 5\r\n");
#else
      Term.print("this radio (SX127x) supports sf 7 only\r\n");
#endif
      return;
    }
    g_settings.sf = (uint8_t)v;
    if (g_settings.sf != 5 && g_settings.narrowBw) {
      g_settings.narrowBw = false;
      radio::applyBandwidth();
      Term.print("Bandwidth back to 125 kHz (62.5 kHz only fits a slot at SF5)\r\n");
    }
    Term.printf("SF%u: every node in net %s must use the same (set sf %u on each). %s\r\n", g_settings.sf, g_settings.call,
                  g_settings.sf, g_settings.sf < 7 ? "Shorter airtime, about 3 dB less range per step; SX1276 boards can't join." : "");
  } else if (!strcasecmp(key, "bw")) {
    if (!strcmp(val, "125")) {
      g_settings.narrowBw = false;
    } else if (!strcmp(val, "62.5") || !strcmp(val, "62")) {
      if (g_settings.sf != 5) {
        Term.print("62.5 kHz needs set sf 5 first: at SF6/SF7 a voice packet doesn't fit a 120 ms slot\r\n");
        return;
      }
      g_settings.narrowBw = true;
    } else {
      Term.print("usage: set bw 125|62.5\r\n");
      return;
    }
    radio::applyBandwidth();
    Term.printf("Bandwidth %.1f kHz: every node of the net must use the same (and the same sf)\r\n", loraBwKHz());
  } else if (!strcasecmp(key, "base70")) {
    float mhz = atof(val);
    uint32_t khz = (uint32_t)(mhz * 1000.0f + 0.5f);
    if (khz < 420000 || khz > 448200) {
      Term.print("base70 must be 420.0-448.2 MHz (10 channels 200 kHz apart must fit in 420-450)\r\n");
      return;
    }
    g_settings.base70kHz = khz;
    if (g_settings.band == Band::Ham70) radio::setChannel(g_settings.channel);  // retune the fixed channel
    Term.printf("70cm channels %.3f-%.3f MHz, every node of the net must match; ID on %.3f MHz\r\n", ch70BaseMHz(),
                  ch70BaseMHz() + CH_STEP_MHZ * (CH70_COUNT - 1), idFreqMHz());
    rejoin = true;
  } else if (!strcasecmp(key, "block") || !strcasecmp(key, "unblock")) {
    bool add = !strcasecmp(key, "block");
    if (add && !strcasecmp(val, "clear")) {
      memset(g_settings.blockMask, 0, sizeof(g_settings.blockMask));
      Term.print("No channels blocked.\r\n");
    } else {
      // <MHz> or <MHz>-<MHz>: every channel whose 125 kHz signal overlaps it.
      char* dash = strchr(val + 1, '-');
      float lo = atof(val), hi = dash ? atof(dash + 1) : lo;
      if (hi < lo) { float t = lo; lo = hi; hi = t; }
      uint8_t m[16];
      memcpy(m, g_settings.blockMask, 16);
      int hit = 0;
      for (int c = 0; c < CH_COUNT; c++) {
        float f = radio::channelMHz((uint8_t)c);
        if (f + 0.0625f <= lo || f - 0.0625f >= hi) continue;
        if (c == g_settings.channel && add) continue;  // the time acquisition channel stays
        if (add) m[c >> 3] |= (uint8_t)(1 << (c & 7));
        else m[c >> 3] &= (uint8_t)~(1 << (c & 7));
        hit++;
      }
      if (!hit) {
        Term.printf("usage: set %s <MHz>[-<MHz>] (no %s channel there)%s\r\n", key, bandName(g_settings.band),
                      add ? ", or set block clear" : "");
        return;
      }
      int n = 0;
      for (int c = 0; c < CH_COUNT; c++) n += (m[c >> 3] >> (c & 7)) & 1;
      if (n > hopseq::MAX_SKIP) {
        Term.printf("too many: at most %d hop channels can be left out (keeps 96, Part 15.247 needs 50)%s\r\n", hopseq::MAX_SKIP,
                      g_settings.band == Band::Ham70 ? "; on 70cm that is 2 of the 10 frequencies" : "");
        return;
      }
      memcpy(g_settings.blockMask, m, 16);
    }
    net::blockChanged();
    printBlocks();
  } else if (!strcasecmp(key, "hopadapt")) {
    if (!strcasecmp(val, "on")) g_settings.hopAdapt = true;
    else if (!strcasecmp(val, "off")) g_settings.hopAdapt = false;
    else {
      Term.print("usage: set hopadapt on|off\r\n");
      return;
    }
  } else if (!strcasecmp(key, "hopbusy")) {
    long v;
    if (!parseNum(val, 5, 90, v)) {
      Term.print("hopbusy must be 5-90 (% of quiet slots busy)\r\n");
      return;
    }
    g_settings.hopBusyPct = (uint8_t)v;
  } else if (!strcasecmp(key, "lbt")) {
    long v;
    if (!strcasecmp(val, "off")) g_settings.lbtDbm = 0;
    else if (parseNum(val, -120, -40, v)) g_settings.lbtDbm = (int8_t)v;
    else {
      Term.print("usage: set lbt <-120..-40 dBm> | off\r\n");
      return;
    }
  } else if (!strcasecmp(key, "survey")) {
    if (!strcasecmp(val, "on")) g_settings.survey = true;
    else if (!strcasecmp(val, "off")) g_settings.survey = false;
    else {
      Term.print("usage: set survey on|off\r\n");
      return;
    }
  } else if (!strcasecmp(key, "retries")) {
    long v;
    if (!parseNum(val, 0, 5, v)) {
      Term.print("retries must be 0-5\r\n");
      return;
    }
    g_settings.textRetries = (uint8_t)v;
  } else if (!strcasecmp(key, "posecho")) {
    if (!strcasecmp(val, "off")) g_settings.posEcho = 0;
    else if (!strcasecmp(val, "line")) g_settings.posEcho = 1;
    else if (!strcasecmp(val, "csv")) g_settings.posEcho = 2;
    else {
      Term.print("usage: set posecho line|csv|off\r\n");
      return;
    }
  } else if (!strcasecmp(key, "idfreq")) {
    if (!strcasecmp(val, "default")) {
      g_settings.idFreqKHz = 0;
    } else {
      float mhz = atof(val);
      uint32_t khz = (uint32_t)(mhz * 1000.0f + 0.5f);
      if (!idFreqValid(khz, g_settings.band)) {
        Term.printf("idfreq must be inside the %s band (%s)\r\n", bandName(g_settings.band),
                      g_settings.band == Band::Ham70 ? "420-450 MHz" : g_settings.band == Band::Ham33 ? "902-928 MHz" : "915 has no ID");
        return;
      }
      g_settings.idFreqKHz = khz;
    }
    Term.printf("ID frequency %.3f MHz\r\n", idFreqMHz());
  } else if (!strcasecmp(key, "band")) {
    Band b;
    if (!parseBand(val, b)) {
      Term.print("band must be 915 (Part 15), 33cm or 70cm (Part 97 amateur)\r\n");
      return;
    }
#ifdef BAND_70CM_ONLY
    if (b != Band::Ham70) {
      Term.print("this board's radio is a 400 MHz module: only 70cm works\r\n");
      return;
    }
#endif
    g_settings.band = b;
    settingsSave();
    if (b == Band::Ham70)
      Term.print("70cm needs a 433 MHz board and antenna; a 915 MHz board's RF filter blocks most of the signal.\r\n");
    if (bandIsHam(b) && !myCallIsSet())
      Term.print("Amateur band: set your call sign with set mycall <CALL> or the node won't transmit.\r\n");
    Term.printf("Band %s saved; type reboot to use it. All nodes in a net must use the same band.\r\n", bandName(b));
    return;
  } else if (!strcasecmp(key, "time")) {
    TimeMode m;
    if (!parseTimeMode(val, m)) {
      Term.print("time mode must be auto, gps or local\r\n");
      return;
    }
    if (!strcasecmp(val, "bench") || !strcasecmp(val, "benchmaster"))
      Term.print("bench and benchmaster are now time auto: the time source is chosen by itself\r\n");
    g_settings.timeMode = m;
    timebase::reset();
    timesrc::begin();
    if (m == TimeMode::Local && !bandIsHam(g_settings.band))
      Term.print("note: local time on the 915 band is receive only (no fixed-channel transmit under Part 15.247)\r\n");
    rejoin = true;
  } else {
    Term.printf("unknown setting '%s'\r\n", key);
    return;
  }
  settingsSave();
  if (rejoin) net::restart();
  Term.print("ok\r\n");
}

static void cmdAudio(const char* what, const char* val, bool extra) {
  if (!audio::available()) {
    audio::printStatus(Term);
    return;
  }
  if (!what) {
    audio::printStatus(Term);
    return;
  }
  bool on = val && !strcasecmp(val, "on");
  bool off = val && !strcasecmp(val, "off");
  if (extra) {
    Term.print("too many words. Type help.\r\n");
  } else if (!strcasecmp(what, "loop") && (on || off || (val && (!strcasecmp(val, "ptt") || !strcasecmp(val, "codec"))))) {
    audio::setLoopback(on ? audio::Loop::On : off ? audio::Loop::Off
                       : !strcasecmp(val, "ptt") ? audio::Loop::Ptt : audio::Loop::Codec);
    if (!strcasecmp(val, "codec")) Term.print("Hold PTT and talk: you hear yourself through Codec2 (no radio). PTT won't transmit until 'audio loop off'.\r\n");
    if (!off) audio::setTone(false);
    Term.printf("Audio loopback %s.\r\n", val);
  } else if (!strcasecmp(what, "tone") && (on || off)) {
    audio::setTone(on);
    Term.printf("Test tone %s.\r\n", val);
  } else if (!strcasecmp(what, "meter") && (on || off)) {
    audio::setMeter(on);
    Term.printf("Mic meter %s.\r\n", val);
  } else if (!strcasecmp(what, "gain") && val) {
    long db;
    if (!parseNum(val, -40, 30, db)) {
      Term.print("gain must be -40 to 30 dB\r\n");
    } else {
      audio::setGainDb((int)db);
      g_settings.audioGainDb = (int8_t)db;
      settingsSave();
      Term.printf("Audio gain %ld dB (saved).\r\n", db);
    }
  } else if (!strcasecmp(what, "micgain") && val) {
    long db;
    if (!parseNum(val, -10, 30, db)) {
      Term.print("mic gain must be -10 to 30 dB\r\n");
    } else {
      audio::setMicGainDb((int)db);
      g_settings.micGainDb = (int8_t)db;
      settingsSave();
      Term.printf("Mic gain %ld dB (saved).\r\n", db);
    }
  } else if (!strcasecmp(what, "mic") && val && (!strcasecmp(val, "left") || !strcasecmp(val, "right"))) {
    bool ok = audio::setMicRight(!strcasecmp(val, "right"));
    Term.printf(ok ? "Mic reads the %s channel.\r\n" : "Mic restart failed (%s).\r\n", val);
  } else {
    Term.print("usage: audio | audio loop on|off|ptt|codec | audio micgain <dB> | audio tone on|off | audio meter on|off | audio mic left|right | audio gain <-40..30>\r\n");
  }
}

// Watch the free GPIOs for 3 s and report which ones toggle. With the GPS TX wired to
// some pad, that pad shows hundreds of edges, which names its GPIO number.
static void pinScan() {
#if defined(BOARD_XIAO_S3_WIO)
  static const int8_t cand[] = {1, 2, 3, 4, 5, 6, 43, 44};
#elif defined(BOARD_HELTEC_V3)
  static const int8_t cand[] = {1, 2, 3, 4, 5, 6, 7, 19, 20, 38, 39, 40, 41, 42, 45, 46, 47, 48};
#else
  static const int8_t cand[] = {2, 4, 12, 13, 15, 16, 17, 21, 22, 23, 25, 32, 33, 34, 36, 37, 38, 39};
#endif
  const int n = sizeof(cand);
  bool watch[sizeof(cand)];
  int last[sizeof(cand)];
  uint32_t edges[sizeof(cand)] = {0};
  for (int i = 0; i < n; i++) {
    int p = cand[i];
    // Already inputs: leave their setup alone and just read them.
    bool input = p == g_settings.gpsRx || p == g_settings.gpsPps;
#if HAS_AUDIO
    // Audio pins carry the mic's I2S data and clocks (busy all the time) or PTT:
    // never a GPS, so leave them out.
    bool driven = p == PIN_AUDIO_OUT || p == PIN_MIC_SCK || p == PIN_MIC_WS || p == PIN_MIC_SD || p == PIN_PTT;
#else
    bool driven = pinUse(p) != nullptr;
#endif
    // Skip pins this firmware drives (outputs, I2S clocks, GPS TX); strapping and JTAG
    // pins are fine to read after boot.
    driven = driven || p == PIN_SLOT_DEBUG || p == g_settings.gpsTx;
    watch[i] = input || !driven;
    if (watch[i] && !input) pinMode(p, INPUT);
    last[i] = watch[i] ? digitalRead(p) : 0;
  }
  Term.print("Watching free GPIOs for 3 s...\r\n");
  uint32_t t0 = millis();
  while (millis() - t0 < 3000) {
    for (int i = 0; i < n; i++) {
      if (!watch[i]) continue;
      int v = digitalRead(cand[i]);
      if (v != last[i]) {
        edges[i]++;
        last[i] = v;
      }
    }
  }
  int best = -1;
  for (int i = 0; i < n; i++) {
    if (!watch[i]) continue;
    Term.printf("  GPIO%-2d %s  %lu edges%s\r\n", cand[i], last[i] ? "high" : "low ", (unsigned long)edges[i],
                  cand[i] == g_settings.gpsRx ? "  (gps rx now)" : cand[i] == g_settings.gpsPps ? "  (gps pps now)" : "");
    if (edges[i] > 50 && (best < 0 || edges[i] > edges[best])) best = i;
  }
  char tx[8];
  if (g_settings.gpsTx >= 0) snprintf(tx, sizeof(tx), "%d", g_settings.gpsTx);
  else strcpy(tx, "none");
  int bp = best >= 0 ? cand[best] : -1;
  if (bp >= 0 && bp == g_settings.gpsRx) {
    Term.printf("GPS data is arriving on GPIO%d, the gps rx pin now: the GPS TX wire is right.\r\n", bp);
  } else if (bp >= 0 && bp == g_settings.gpsPps) {
    // Never suggest one pin for both: the GPS TX and PPS wires look swapped.
    Term.printf("Serial data is on GPIO%d, the PPS pin: the GPS TX and PPS wires look swapped.\r\n", bp);
    if (g_settings.gpsRx >= 0)
      Term.printf("Swap the two wires, or keep them and use: set gps %d %s %d\r\n", bp, tx, g_settings.gpsRx);
    else
      Term.printf("Move the GPS TX wire to a free pin, or use: set gps %d %s none\r\n", bp, tx);
  } else if (bp >= 0) {
    Term.printf("GPS TX looks like GPIO%d (serial data makes hundreds of edges). Use: set gps %d %s ", bp, bp, tx);
    if (g_settings.gpsPps >= 0) Term.printf("%d\r\n", g_settings.gpsPps);
    else Term.print("none\r\n");
  } else
    Term.print("No busy pin found. A GPS sends data every second, so its TX isn't on any of these pins.\r\n");
  Term.print("PPS shows 2 edges per second, and only once the GPS has a fix. Reboot after changing pins.\r\n");
}

static void printScan(bool all);
static void cmdSurvey(const char* a1, const char* a2, const char* a3);

// Text mode, "@CALL text": catch a target that can't work before sending. Returns
// false (and says why) to refuse; an unknown call only gets a note, since a Pi bridge
// may know it on another net.
struct KnownCalls {
  char list[120];
  bool found;
  const char* want;
};
static void collectCall(const char* name, void* ctx) {
  KnownCalls* k = (KnownCalls*)ctx;
  if (!strcasecmp(name, g_settings.name)) return;
  if (!strcasecmp(name, k->want)) k->found = true;
  size_t n = strlen(k->list);
  if (n + strlen(name) + 2 < sizeof(k->list)) snprintf(k->list + n, sizeof(k->list) - n, "%s%s", n ? " " : "", name);
}
static bool checkDirected(const char* line) {
  if (line[0] != '@') return true;
  char to[16];
  size_t i = 0;
  while (line[i + 1] && line[i + 1] != ' ' && line[i + 1] != ',' && line[i + 1] != ':' && i < sizeof(to) - 1) {
    to[i] = line[i + 1];
    i++;
  }
  to[i] = 0;
  KnownCalls k = {{0}, false, to};
  net::forEachName(collectCall, &k);
  const char* known = k.list[0] ? k.list : "none heard yet (see who)";
  if (!to[0] || strchr(line, ' ') == nullptr) {
    Term.printf("(not sent: put the call sign right after @ and then the text, e.g. @W6MRR-2 hello. Calls in this net: %s)\r\n", known);
    return false;
  }
  if (!strcasecmp(to, "ALL")) return true;  // every net behind a Pi bridge
  if (!strcasecmp(to, g_settings.name)) {
    Term.printf("(not sent: %s is this node's own call. Calls in this net: %s)\r\n", to, known);
    return false;
  }
  if (!k.found && !strcasecmp(to, "CALL")) {
    Term.printf("(not sent: replace CALL with the call sign, e.g. @W6MRR-2 hello. Calls in this net: %s)\r\n", known);
    return false;
  }
  if (!k.found && !bridge::isRemote(to))
    Term.printf("(note: %s isn't in this net; calls here: %s. Sending anyway in case a Pi bridge knows it.)\r\n", to, known);
  return true;
}

static void runCommand(char* line) {
  char* cmd = strtok(line, " \t");
  if (!cmd) return;
  char* a1 = strtok(nullptr, " \t");
  char* a2 = strtok(nullptr, " \t");
  char* a3 = strtok(nullptr, " \t");
  char* a4 = strtok(nullptr, " \t");

  if (!strcasecmp(cmd, "help") || !strcmp(cmd, "?")) {
    help();
  } else if (!strcasecmp(cmd, "status")) {
    app::printStatus(Term);
  } else if (!strcasecmp(cmd, "pos")) {
    pos::printPos(Term);
  } else if (!strcasecmp(cmd, "scan")) {
    if (a1 && !strcasecmp(a1, "reset")) {
      radio::resetChannelStats();
      Term.print("Channel survey cleared.\r\n");
    } else {
      printScan(a1 && !strcasecmp(a1, "all"));
    }
  } else if (!strcasecmp(cmd, "survey")) {
    cmdSurvey(a1, a2, a3);
  } else if (!strcasecmp(cmd, "set") && a1 && !strcasecmp(a1, "pos")) {
    if (a2 && !strcasecmp(a2, "gps") && !a3) {
      g_settings.posFixed = false;
      settingsSave();
      Term.print("Position from the GPS.\r\n");
    } else if (a2 && a3) {
      double lat = atof(a2), lon = atof(a3), alt = a4 ? atof(a4) : 0;
      if (lat < -90 || lat > 90 || lon < -180 || lon > 180 || alt < -500 || alt > 50000) {
        Term.print("usage: set pos <lat> <lon> [alt_m], decimal degrees, e.g. set pos 37.3318 -122.0312 25\r\n");
        return;
      }
      g_settings.posFixed = true;
      g_settings.posLatE7 = (int32_t)lround(lat * 1e7);
      g_settings.posLonE7 = (int32_t)lround(lon * 1e7);
      g_settings.posAltCm = (int32_t)lround(alt * 100);
      settingsSave();
      Term.printf("Fixed position %.6f %.6f, %.0f m (set pos gps to use the GPS again)\r\n", lat, lon, alt);
    } else {
      Term.print("usage: set pos <lat> <lon> [alt_m]  |  set pos gps\r\n");
    }
  } else if (!strcasecmp(cmd, "who")) {
    net::printWho(Term);
  } else if (!strcasecmp(cmd, "gps")) {
    gps::printStatus(Term);
  } else if (!strcasecmp(cmd, "text")) {
    s_mode = Mode::Text;
    Term.printf("Text mode. Messages go to all nodes in net %s (max %d chars).\r\n"
                  "To address one node, start with @ and its call sign, e.g. @W6MRR-2 hello\r\n"
                  "Each text is acknowledged; you see who heard it. Type exit to leave.\r\n",
                  g_settings.call, MSG_TEXT_MAX);
  } else if (!strcasecmp(cmd, "test")) {
    if (a1 && !strcasecmp(a1, "on")) {
      app::setTestMode(true);
      Term.print("Test mode on. Type 'test off' to stop, 'stats' for a summary.\r\n");
    } else if (a1 && !strcasecmp(a1, "off")) {
      app::setTestMode(false);
      Term.print("Test mode off.\r\n");
    } else {
      Term.printf("Test mode is %s. usage: test on|off\r\n", app::testMode() ? "on" : "off");
    }
  } else if (!strcasecmp(cmd, "stats")) {
    if (a1 && !strcasecmp(a1, "reset")) {
      app::resetStats();
      Term.print("Stats cleared.\r\n");
    } else {
      app::printStats(Term);
    }
  } else if (!strcasecmp(cmd, "audio")) {
    cmdAudio(a1, a2, a3 != nullptr);
  } else if (!strcasecmp(cmd, "set") && a1 && !strcasecmp(a1, "gps")) {
    cmdSetGps(a2, a3, a4, strtok(nullptr, " \t") != nullptr);
  } else if (!strcasecmp(cmd, "set")) {
    cmdSet(a1, a2, a3 != nullptr);
  } else if (!strcasecmp(cmd, "pinscan")) {
    pinScan();
  } else if (!strcasecmp(cmd, "rejoin")) {
    timesrc::rejoin();
  } else if (!strcasecmp(cmd, "scout")) {
    if (timesrc::scoutNow())
      Term.printf("Scouting the acquisition channel for %lu s; other time sources heard are listed.\r\n",
                  (unsigned long)(127UL * SLOT_US / 1000000UL + 2));
    else
      Term.print("Can't scout now (needs time auto, hopping and sync; or a scout or net move is under way).\r\n");
  } else if (!strcasecmp(cmd, "reboot")) {
    Term.print("Rebooting...\r\n");
    Term.flush();
    ESP.restart();
  } else {
    Term.printf("Unknown command '%s'. Type help.\r\n", cmd);
  }
}

static bool isExitWord(const char* s) {
  static const char* words[] = {"/exit", "/quit", "/q", "exit", "quit"};
  for (const char* w : words)
    if (!strcasecmp(s, w)) return true;
  return false;
}

// `survey on [seconds] [chan]` / `survey off`: the drive survey (survey.cpp).
static void cmdSurvey(const char* a1, const char* a2, const char* a3) {
  if (!a1) {
    survey::printStatus(Term);
    return;
  }
  if (!strcasecmp(a1, "off") || !strcasecmp(a1, "stop")) {
    if (!survey::active()) Term.print("Drive survey is off.\r\n");
    survey::stop();
    return;
  }
  if (strcasecmp(a1, "on") && strcasecmp(a1, "start")) {
    Term.print("usage: survey on [seconds] [chan]  |  survey off\r\n");
    return;
  }
  uint32_t secs = 5;
  bool chan = false;
  const char* args[2] = {a2, a3};
  for (const char* a : args) {
    if (!a) continue;
    if (!strcasecmp(a, "chan") || !strcasecmp(a, "all")) {
      chan = true;
    } else {
      long v = atol(a);
      if (v < 2 || v > 3600) {
        Term.print("usage: survey on [seconds 2-3600, default 5] [chan]\r\n");
        return;
      }
      secs = (uint32_t)v;
    }
  }
  survey::start(secs, chan);
}

// `scan`: what the idle-time survey has seen on each channel.
static void printScan(bool all) {
  const radio::ChanStat* cs = radio::channelStats();
  int nch = g_settings.band == Band::Ham70 ? CH70_COUNT : 127;
  float thr = g_settings.lbtDbm != 0 ? g_settings.lbtDbm : -90.0f;
  uint32_t total = 0;
  for (int i = 0; i < nch; i++) total += cs[i].slots;
  Term.printf("Channel survey: %lu quiet slots measured on %d channels, busy = above %.0f dBm or another LoRa net heard%s\r\n",
                (unsigned long)total, nch, thr, g_settings.survey ? "" : " (survey off: set survey on)");
  const radio::Counters& rc = radio::counters();
  unsigned long ended = (unsigned long)(rc.svMeasured + rc.svOwnNet + rc.svNoReading);
  if (ended)
    Term.printf("Slots since boot: %lu measured, %lu not counted (we sent, heard our own net, or retune failed), %lu with no reading (radio not listening)\r\n",
                  (unsigned long)rc.svMeasured, (unsigned long)rc.svOwnNet, (unsigned long)rc.svNoReading);
  if (!total) {
    // Say why nothing has been measured.
    if (!g_settings.survey) Term.print("Nothing measured: the survey is off (set survey on).\r\n");
    else if (survey::active()) Term.print("Nothing measured: the drive survey is running (survey off to go back).\r\n");
    else if (!g_settings.hop) Term.print("Nothing measured: hopping is off (set hop on). The survey runs only on the slot schedule.\r\n");
    else if (g_settings.timeMode == TimeMode::Local) Term.print("Nothing measured: set time local has no slots. Use set time auto.\r\n");
    else if (!timebase::synced()) Term.print("Nothing measured: no time sync yet, so the node isn't on the slot schedule. Check the Time src line in status (GPS fix, or a time source in range).\r\n");
    else if (!ended) Term.print("Nothing measured yet: the node has just started hopping. Try again in a few seconds.\r\n");
    else if (g_settings.powerSave) Term.print("Nothing measured: power save keeps the radio off in idle slots (set powersave off).\r\n");
    else Term.print("Nothing measured: every slot was busy with our own net or the radio wasn't listening (see the counts above).\r\n");
    return;
  }
  // Map, one character per channel: ' ' no data, . <1% busy, - <5%, + <20%, # 20% or more.
  Term.print("map 0");
  for (int i = 1; i < nch && i < 10; i++) Term.print(" ");
  Term.print(nch > 10 ? "10        20        30        40        50        60        70        80        90        100       110       120\r\n    " : "\r\n    ");
  char map[128 + 3];
  for (int i = 0; i < nch; i++) {
    const radio::ChanStat& c = cs[i];
    float b = c.slots ? 100.0f * c.busy / c.slots : 0;
    map[i] = !c.slots ? ' ' : b < 1 ? '.' : b < 5 ? '-' : b < 20 ? '+' : '#';
  }
  strcpy(map + nch, "\r\n");
  Term.print(map);
  // Busiest channels first (or every channel with `scan all`).
  int order[127];
  for (int i = 0; i < nch; i++) order[i] = i;
  auto pct = [&](int i) { return cs[i].slots ? (float)cs[i].busy / cs[i].slots : -1.0f; };
  for (int i = 1; i < nch; i++)
    for (int j = i; j > 0 && pct(order[j]) > pct(order[j - 1]); j--) {
      int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
    }
  Term.print("  ch      MHz   slots  busy%  other-net  avg dBm  peak dBm\r\n");
  int shown = 0;
  for (int k = 0; k < nch; k++) {
    int i = all ? k : order[k];
    const radio::ChanStat& c = cs[i];
    if (!c.slots) continue;
    if (!all && (shown >= 10 || c.busy == 0)) break;
    Term.printf("%4d %8.3f %7lu %6.1f %10lu %8.1f %9.1f\r\n", i, radio::channelMHz((uint8_t)i), (unsigned long)c.slots,
                  100.0f * c.busy / c.slots, (unsigned long)c.foreign, c.avgDbm, c.peakDbm);
    shown++;
  }
  if (!shown) Term.print("(no busy channels seen)\r\n");
  net::printHopSet(Term);
  Term.printf("Listen before talk: %s, %lu packets held for a later slot\r\n",
                g_settings.lbtDbm ? "on" : "off", (unsigned long)radio::counters().lbtHeld);
}

static void handleLine() {
  s_line[s_len] = 0;
  // Trim leading/trailing spaces so " /exit " still works.
  while (s_len > 0 && s_line[s_len - 1] == ' ') s_line[--s_len] = 0;
  size_t lead = 0;
  while (s_line[lead] == ' ') lead++;
  if (lead) {
    memmove(s_line, s_line + lead, s_len - lead + 1);
    s_len -= lead;
  }
  if (!strncmp(s_line, "$FHB,", 5)) {  // a frame from the Pi bridge program
    bridge::onLine(s_line);
    s_len = 0;
    return;
  }
  Term.print("\r\n");
  if (s_mode == Mode::Text) {
    if (isExitWord(s_line)) {
      s_mode = Mode::Command;
      Term.print("Back to command mode.\r\n");
    } else if (s_len > 0) {
      const char* why;
      if (!app::canSend(why)) {
        // Don't queue: a backlog would all go out at once when the node joins.
        Term.printf("(not sent: %s - type exit, then status)\r\n", why);
      } else {
        if (s_len > MSG_TEXT_MAX) Term.printf("(cut to %d chars)\r\n", MSG_TEXT_MAX);
      }
      if (!*why) s_line[MSG_TEXT_MAX < s_len ? MSG_TEXT_MAX : s_len] = 0;
      if (!*why && checkDirected(s_line)) {
        const char* err;
        if (app::sendText(s_line, err)) Term.printf("[me] %s\r\n", s_line);
        else Term.printf("(not sent: %s)\r\n", err);
      }
    }
  } else {
    runCommand(s_line);
  }
  s_len = 0;
  showPrompt();
}

void begin() {
  Term.printf("\r\nFH-TDMA LoRa node %s, net %s, %s (ID %u). Type help.\r\n", FW_VERSION, g_settings.call,
                g_settings.name, g_settings.nodeId);
  showPrompt();
}

void loop() {
  while (Term.available()) {
    char c = (char)Term.read();
    s_lastInputMs = millis() | 1;
    if (c == '\n' && s_lastWasCR) {  // CRLF: already handled the CR
      s_lastWasCR = false;
      continue;
    }
    s_lastWasCR = (c == '\r');
    if (c == '\r' || c == '\n') {
      handleLine();
    } else if (c == 8 || c == 127) {  // backspace
      if (s_len > 0) {
        s_len--;
        Term.print("\b \b");
      }
    } else if (c == 3) {  // Ctrl-C leaves text mode / clears the line
      s_len = 0;
      if (s_mode == Mode::Text) {
        s_mode = Mode::Command;
        Term.print("\r\nBack to command mode.");
      }
      Term.print("\r\n");
      showPrompt();
    } else if (c >= 32 && c <= 126 && s_len < sizeof(s_line) - 1) {
      s_line[s_len++] = c;
      if (!g_settings.bridge) Term.write(c);
    }
  }
}

}  // namespace terminal
