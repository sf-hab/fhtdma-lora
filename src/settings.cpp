#include "settings.h"
#include <ctype.h>
#include "config.h"
#include <Preferences.h>
#include <mbedtls/sha256.h>
#include "hopseq.h"

Settings g_settings;
static uint8_t s_netTag = 0;
static Preferences prefs;

static void defaults() {
  strlcpy(g_settings.call, "SF-HAB", sizeof(g_settings.call));
  g_settings.nodeId = 1;
  g_settings.channel = CH_DEFAULT;
  g_settings.powerDbm = LORA_POWER_DEFAULT;
  g_settings.timeMode = TimeMode::Auto;  // GPS if locked, else follow or become a time source
  g_settings.testIntervalMs = 1000;
  g_settings.slots = 8;
  g_settings.hop = true;
  g_settings.name[0] = 0;  // net::begin() fills in N-XXXX
  g_settings.netMode = NetMode::Managed;
  g_settings.listenSec = 20;
  g_settings.gpsRx = PIN_GPS_RX;
  g_settings.gpsTx = PIN_GPS_TX;
  g_settings.gpsPps = PIN_GPS_PPS;
  g_settings.audioGainDb = -12;
  g_settings.micGainDb = 12;
  g_settings.voiceOn = true;
  g_settings.voiceBitrate = 2400;
#ifdef BAND_70CM_ONLY
  g_settings.band = Band::Ham70;
#else
  g_settings.band = Band::Ism915;
#endif
  g_settings.stationId = StationId::Both;
  g_settings.idFreqKHz = 0;
  g_settings.posIntervalSec = 120;
  g_settings.posEcho = 1;
  g_settings.textRetries = 2;
  g_settings.lbtDbm = -90;
  g_settings.survey = true;
  g_settings.apc = true;
  g_settings.apcMarginDb = 15;
  g_settings.hopAdapt = true;
  g_settings.sf = LORA_SF;
  g_settings.powerSave = false;
  g_settings.lightSleep = false;
  g_settings.bridge = false;
  g_settings.fixedFreq = false;
  g_settings.netMove = true;
  g_settings.monitor = false;
  g_settings.ble = false;
  g_settings.base70kHz = (uint32_t)(CH70_BASE_MHZ * 1000.0f + 0.5f);
  g_settings.narrowBw = false;
  g_settings.hopBusyPct = 20;
  g_settings.posFixed = false;
  g_settings.posLatE7 = g_settings.posLonE7 = g_settings.posAltCm = 0;
}

const char* pinUse(int p) {
  if (p < 0) return nullptr;
  if (p == PIN_LORA_SCK || p == PIN_LORA_MISO || p == PIN_LORA_MOSI || p == PIN_LORA_CS || p == PIN_LORA_RST) return "LoRa";
#ifdef PIN_LORA_BUSY
  if (p == PIN_LORA_BUSY) return "LoRa";
#endif
#ifdef PIN_LORA_DIO0
  if (p == PIN_LORA_DIO0) return "LoRa";
#endif
  if (p == PIN_LORA_DIO1) return "LoRa";
#ifdef PIN_LORA_RXEN
  if (p == PIN_LORA_RXEN) return "LoRa RF switch";
#endif
#ifdef PIN_LORA_TXEN
  if (p == PIN_LORA_TXEN) return "LoRa RF switch";
#endif
  if (p == PIN_OLED_SDA || p == PIN_OLED_SCL || p == PIN_OLED_RST) return "OLED";
  if (p == PIN_VEXT) return "OLED power (Vext)";
  if (p == PIN_LED) return "LED";
  if (p == PIN_SLOT_DEBUG) return "slot debug output";
#if HAS_AUDIO
  if (p == PIN_MIC_SCK || p == PIN_MIC_WS || p == PIN_MIC_SD) return "INMP441 mic";
  if (p == PIN_AUDIO_OUT) return "audio out";
  if (p == PIN_PTT) return "PTT";
#endif
#if defined(BOARD_XIAO_S3_WIO)
  if (p == 19 || p == 20) return "native USB (the terminal)";
  if (p == 0 || p == 3 || p == 45 || p == 46) return "a boot strapping pin";
  if (p >= 26 && p <= 37) return "flash/PSRAM";
  if (p > 48 || (p >= 22 && p <= 25)) return "not a usable GPIO";
#elif defined(BOARD_HELTEC_V3)
  if (p == 43 || p == 44) return "USB serial (the terminal)";
  if (p == 0) return "PRG button";
  if (p == 3 || p == 45 || p == 46) return "a boot strapping pin";
  if (p == 26 || (p >= 33 && p <= 38)) return "flash/SubSPI (reserved by Heltec)";
  if (p >= 39 && p <= 42) return "JTAG (not recommended)";
  if (p > 48 || (p >= 22 && p <= 32)) return "not a usable GPIO";
#else
  if (p == 1 || p == 3) return "USB serial (the terminal)";
  if (p == 0 || p == 2 || p == 5 || p == 12 || p == 15) return "a boot strapping pin";
  if (p > 39 || (p >= 6 && p <= 11)) return "not a usable GPIO";
#endif
  return nullptr;
}

void settingsLoad() {
  defaults();
  prefs.begin("fhtdma", true);
  prefs.getString("call", g_settings.call, sizeof(g_settings.call));
  prefs.getString("hgrp", g_settings.hopGroup, sizeof(g_settings.hopGroup));
  g_settings.netNum = prefs.getUChar("netn", 0);
  if (g_settings.netNum > 9) g_settings.netNum = 0;
  if (g_settings.call[0] == 0) strlcpy(g_settings.call, "SF-HAB", sizeof(g_settings.call));
  g_settings.nodeId = prefs.getUChar("id", g_settings.nodeId);
  g_settings.channel = prefs.getUChar("ch", g_settings.channel);
  g_settings.powerDbm = prefs.getChar("pwr", g_settings.powerDbm);
  g_settings.timeMode = (TimeMode)prefs.getUChar("time", (uint8_t)g_settings.timeMode);
  g_settings.testIntervalMs = prefs.getUShort("tint", g_settings.testIntervalMs);
  g_settings.slots = prefs.getUShort("n", g_settings.slots);
  g_settings.hop = prefs.getBool("hop", g_settings.hop);
  prefs.getString("name", g_settings.name, sizeof(g_settings.name));
  g_settings.netMode = (NetMode)prefs.getUChar("nmode", (uint8_t)g_settings.netMode);
  g_settings.band = (Band)prefs.getUChar("band", (uint8_t)g_settings.band);
  if ((uint8_t)g_settings.band > (uint8_t)Band::Ham70) g_settings.band = Band::Ism915;
#ifdef BAND_70CM_ONLY
  g_settings.band = Band::Ham70;  // 400 MHz module: nothing else suits its RF filter
#endif
  g_settings.listenSec = prefs.getUShort("listen", g_settings.listenSec);
  g_settings.gpsRx = prefs.getChar("grx", g_settings.gpsRx);
  g_settings.gpsTx = prefs.getChar("gtx", g_settings.gpsTx);
  g_settings.gpsPps = prefs.getChar("gpps", g_settings.gpsPps);
  g_settings.audioGainDb = prefs.getChar("again", g_settings.audioGainDb);
  g_settings.micGainDb = prefs.getChar("mgain", g_settings.micGainDb);
  g_settings.voiceOn = prefs.getBool("voice", g_settings.voiceOn);
  g_settings.voiceBitrate = prefs.getUShort("codec", g_settings.voiceBitrate);
  g_settings.stationId = (StationId)prefs.getUChar("sid", (uint8_t)g_settings.stationId);
  g_settings.idFreqKHz = prefs.getULong("idf", g_settings.idFreqKHz);
  g_settings.posIntervalSec = prefs.getUShort("pint", g_settings.posIntervalSec);
  g_settings.posEcho = prefs.getUChar("pecho", g_settings.posEcho);
  g_settings.textRetries = prefs.getUChar("tretry", g_settings.textRetries);
  g_settings.lbtDbm = prefs.getChar("lbt", g_settings.lbtDbm);
  g_settings.survey = prefs.getBool("survey", g_settings.survey);
  g_settings.apc = prefs.getBool("apc", g_settings.apc);
  g_settings.apcMarginDb = prefs.getUChar("apcm", g_settings.apcMarginDb);
  if (g_settings.apcMarginDb < 5 || g_settings.apcMarginDb > 40) g_settings.apcMarginDb = 15;
  g_settings.hopAdapt = prefs.getBool("hopad", g_settings.hopAdapt);
  prefs.getBytes("block", g_settings.blockMask, sizeof(g_settings.blockMask));
  g_settings.sf = prefs.getUChar("sf", g_settings.sf);
  g_settings.powerSave = prefs.getBool("psave", g_settings.powerSave);
  g_settings.lightSleep = prefs.getBool("lslp", g_settings.lightSleep);
  g_settings.bridge = prefs.getBool("brg", g_settings.bridge);
  g_settings.ble = prefs.getBool("ble", g_settings.ble);
  g_settings.fixedFreq = prefs.getBool("fixf", g_settings.fixedFreq);
  g_settings.netMove = prefs.getBool("nmove", g_settings.netMove);
  g_settings.monitor = prefs.getBool("mon", g_settings.monitor);
  g_settings.base70kHz = prefs.getULong("b70", g_settings.base70kHz);
  if (g_settings.base70kHz < 420000 || g_settings.base70kHz > 448200) g_settings.base70kHz = (uint32_t)(CH70_BASE_MHZ * 1000.0f + 0.5f);
  g_settings.narrowBw = prefs.getBool("nbw", false) && g_settings.sf == 5;
#ifdef RADIO_SX1262
  if (g_settings.sf < 5 || g_settings.sf > 7) g_settings.sf = LORA_SF;
#else
  g_settings.sf = LORA_SF;
#endif
  g_settings.hopBusyPct = prefs.getUChar("hopbusy", g_settings.hopBusyPct);
  if (g_settings.hopBusyPct < 5 || g_settings.hopBusyPct > 90) g_settings.hopBusyPct = 20;
  g_settings.posFixed = prefs.getBool("pfix", g_settings.posFixed);
  g_settings.posLatE7 = (int32_t)prefs.getULong("plat", (uint32_t)g_settings.posLatE7);
  g_settings.posLonE7 = (int32_t)prefs.getULong("plon", (uint32_t)g_settings.posLonE7);
  g_settings.posAltCm = (int32_t)prefs.getULong("palt", (uint32_t)g_settings.posAltCm);
  prefs.end();
  if (g_settings.posIntervalSec && (g_settings.posIntervalSec < 10 || g_settings.posIntervalSec > 3600)) g_settings.posIntervalSec = 120;
  if (g_settings.posEcho > 2) g_settings.posEcho = 1;
  if (g_settings.textRetries > 5) g_settings.textRetries = 2;
  if (g_settings.lbtDbm != 0 && (g_settings.lbtDbm < -120 || g_settings.lbtDbm > -40)) g_settings.lbtDbm = -90;
  if ((uint8_t)g_settings.stationId > (uint8_t)StationId::Both) g_settings.stationId = StationId::Both;

  if (g_settings.channel >= CH_COUNT) g_settings.channel = CH_DEFAULT;
  if (g_settings.nodeId == 255) g_settings.nodeId = 1;
  if (g_settings.powerDbm < LORA_POWER_MIN || g_settings.powerDbm > LORA_POWER_MAX) g_settings.powerDbm = LORA_POWER_DEFAULT;
  if (g_settings.timeMode != TimeMode::Local && g_settings.timeMode != TimeMode::Gps) g_settings.timeMode = TimeMode::Auto;
  if (g_settings.testIntervalMs < 200) g_settings.testIntervalMs = 1000;
  if (g_settings.slots < 2 || g_settings.slots > 256) g_settings.slots = 8;
  if ((uint8_t)g_settings.netMode > 1) g_settings.netMode = NetMode::Managed;
  if (g_settings.listenSec < 2 || g_settings.listenSec > 600) g_settings.listenSec = 20;
  if (g_settings.voiceBitrate != 2400 && g_settings.voiceBitrate != 1600 && g_settings.voiceBitrate != 1200)
    g_settings.voiceBitrate = 2400;
  if (g_settings.micGainDb < -10 || g_settings.micGainDb > 30) g_settings.micGainDb = 12;
  if (g_settings.audioGainDb < -40 || g_settings.audioGainDb > 30) g_settings.audioGainDb = -12;
  // A saved GPS pin that now clashes with a board function falls back to the default.
  if (g_settings.gpsRx < 0 || pinUse(g_settings.gpsRx)) g_settings.gpsRx = PIN_GPS_RX;
  if (pinUse(g_settings.gpsTx)) g_settings.gpsTx = PIN_GPS_TX;
  if (pinUse(g_settings.gpsPps)) g_settings.gpsPps = PIN_GPS_PPS;
  recomputeNetTag();
}

void settingsSave() {
  prefs.begin("fhtdma", false);
  prefs.putString("call", g_settings.call);
  prefs.putString("hgrp", g_settings.hopGroup);
  prefs.putUChar("netn", g_settings.netNum);
  prefs.putUChar("id", g_settings.nodeId);
  prefs.putUChar("ch", g_settings.channel);
  prefs.putChar("pwr", g_settings.powerDbm);
  prefs.putUChar("time", (uint8_t)g_settings.timeMode);
  prefs.putUShort("tint", g_settings.testIntervalMs);
  prefs.putUShort("n", g_settings.slots);
  prefs.putBool("hop", g_settings.hop);
  prefs.putString("name", g_settings.name);
  prefs.putUChar("nmode", (uint8_t)g_settings.netMode);
  prefs.putUChar("band", (uint8_t)g_settings.band);
  prefs.putUShort("listen", g_settings.listenSec);
  prefs.putChar("grx", g_settings.gpsRx);
  prefs.putChar("gtx", g_settings.gpsTx);
  prefs.putChar("gpps", g_settings.gpsPps);
  prefs.putChar("again", g_settings.audioGainDb);
  prefs.putChar("mgain", g_settings.micGainDb);
  prefs.putBool("voice", g_settings.voiceOn);
  prefs.putUShort("codec", g_settings.voiceBitrate);
  prefs.putUChar("sid", (uint8_t)g_settings.stationId);
  prefs.putULong("idf", g_settings.idFreqKHz);
  prefs.putUShort("pint", g_settings.posIntervalSec);
  prefs.putUChar("pecho", g_settings.posEcho);
  prefs.putUChar("tretry", g_settings.textRetries);
  prefs.putChar("lbt", g_settings.lbtDbm);
  prefs.putBool("survey", g_settings.survey);
  prefs.putBool("apc", g_settings.apc);
  prefs.putUChar("apcm", g_settings.apcMarginDb);
  prefs.putBool("hopad", g_settings.hopAdapt);
  prefs.putBytes("block", g_settings.blockMask, sizeof(g_settings.blockMask));
  prefs.putUChar("sf", g_settings.sf);
  prefs.putBool("psave", g_settings.powerSave);
  prefs.putBool("lslp", g_settings.lightSleep);
  prefs.putBool("brg", g_settings.bridge);
  prefs.putBool("ble", g_settings.ble);
  prefs.putBool("fixf", g_settings.fixedFreq);
  prefs.putBool("nmove", g_settings.netMove);
  prefs.putBool("mon", g_settings.monitor);
  prefs.putULong("b70", g_settings.base70kHz);
  prefs.putBool("nbw", g_settings.narrowBw);
  prefs.putUChar("hopbusy", g_settings.hopBusyPct);
  prefs.putBool("pfix", g_settings.posFixed);
  prefs.putULong("plat", (uint32_t)g_settings.posLatE7);
  prefs.putULong("plon", (uint32_t)g_settings.posLonE7);
  prefs.putULong("palt", (uint32_t)g_settings.posAltCm);
  prefs.end();
}

void recomputeNetTag() {
  uint8_t key[16];
  hopseq::keyFromCall(g_settings.call, key);  // SHA-256 of the upper-case call sign
  s_netTag = key[0];  // packets of other nets are ignored, in both modes
  // Orthogonal mode: every net of the group hops from the group call's key,
  // offset by 12 channels per net number, so they never share a channel.
  if (orthMode()) hopseq::keyFromCall(g_settings.hopGroup, key);
  hopseq::setKey(key);
}

uint8_t netTag() { return s_netTag; }

float loraBwKHz() { return g_settings.narrowBw ? 62.5f : LORA_BW_KHZ; }
float ch70BaseMHz() { return g_settings.base70kHz / 1000.0f; }

bool orthMode() { return g_settings.hopGroup[0] && g_settings.band != Band::Ham70; }

const char* bandName(Band b) {
  switch (b) {
    case Band::Ism915: return "915";
    case Band::Ham33: return "33cm";
    case Band::Ham70: return "70cm";
  }
  return "?";
}

bool parseBand(const char* s, Band& out) {
  for (uint8_t i = 0; i <= (uint8_t)Band::Ham70; i++) {
    if (strcasecmp(s, bandName((Band)i)) == 0) { out = (Band)i; return true; }
  }
  return false;
}

// Amateur call sign shape: prefix (1-3 letters/digits, at least one letter),
// a digit, then a suffix of 1-4 letters/digits ending in a letter, with an
// optional -SSID of 1-2 digits. W6MRR, K6ATV, KD2ABC-7, 2E0ABC, VE3XYZ.
bool looksLikeCall(const char* c) {
  char base[9];
  strlcpy(base, c, sizeof(base));
  char* dash = strchr(base, '-');
  if (dash) {
    size_t k = strlen(dash + 1);
    if (k < 1 || k > 2 || !isdigit((unsigned char)dash[1]) || (k == 2 && !isdigit((unsigned char)dash[2]))) return false;
    *dash = 0;
  }
  size_t n = strlen(base);
  if (n < 3 || n > 7) return false;
  for (size_t i = 0; i < n; i++)
    if (!isalnum((unsigned char)base[i])) return false;
  if (!isalpha((unsigned char)base[n - 1])) return false;
  // The separating digit is the last digit followed only by letters.
  int d = -1;
  for (int i = (int)n - 1; i >= 0; i--)
    if (isdigit((unsigned char)base[i])) { d = i; break; }
  if (d < 1 || d > 3 || n - 1 - d > 4) return false;
  for (int i = d + 1; i < (int)n; i++)
    if (!isalpha((unsigned char)base[i])) return false;
  for (int i = 0; i < d; i++)
    if (isalpha((unsigned char)base[i])) return true;
  return false;
}

const char* stationIdName(StationId s) {
  switch (s) {
    case StationId::Lora: return "lora";
    case StationId::Cw: return "cw";
    case StationId::Fsk: return "fsk";
    case StationId::Both: return "both";
  }
  return "?";
}

bool parseStationId(const char* s, StationId& out) {
  for (uint8_t i = 0; i <= (uint8_t)StationId::Both; i++)
    if (!strcasecmp(s, stationIdName((StationId)i))) { out = (StationId)i; return true; }
  return false;
}

bool idFreqValid(uint32_t khz, Band b) {
  if (b == Band::Ham70) return khz >= 420000 && khz <= 450000;
  if (b == Band::Ham33) return khz >= 902000 && khz <= 928000;
  return false;
}

float idFreqMHz() {
  if (g_settings.idFreqKHz && idFreqValid(g_settings.idFreqKHz, g_settings.band)) return g_settings.idFreqKHz / 1000.0f;
  uint8_t ch = g_settings.channel;  // default: the fixed channel (914.9 MHz on 33cm, 433.7 MHz on 70cm)
  if (g_settings.band == Band::Ham70) return ch70BaseMHz() + CH_STEP_MHZ * (ch % CH70_COUNT);
  return CH_BASE_MHZ + CH_STEP_MHZ * ch;
}

bool myCallIsSet() { return g_settings.name[0] && looksLikeCall(g_settings.name); }

const char* timeModeName(TimeMode m) {
  switch (m) {
    case TimeMode::Local: return "local";
    case TimeMode::Auto: return "auto";
    case TimeMode::Gps: return "gps";
  }
  return "?";
}

bool parseTimeMode(const char* s, TimeMode& out) {
  if (!strcasecmp(s, "local")) out = TimeMode::Local;
  else if (!strcasecmp(s, "gps")) out = TimeMode::Gps;
  else if (!strcasecmp(s, "auto") || !strcasecmp(s, "bench") || !strcasecmp(s, "benchmaster")) out = TimeMode::Auto;
  else return false;
  return true;
}
