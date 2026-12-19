#pragma once
#include <Arduino.h>

enum class TimeMode : uint8_t {
  Local = 0,  // free-running ESP32 clock, no sync, no slots
  Auto = 1,   // own GPS (PPS) if locked, else the best time beacon heard, else be the source (timesrc.h)
  Gps = 3,    // own GPS NMEA time disciplined by PPS only (2 is unused: loads as auto)
};

enum class NetMode : uint8_t {
  Managed = 0,  // net manager assigns slots (step 3)
  Static = 1,   // fixed slot = node id (step 2)
};

// Band and rules. Logical channels 0..126 (hop sequence, `set ch`) map to radio
// frequencies per band; see radio::channelMHz().
enum class Band : uint8_t {
  Ism915 = 0,  // 902-928 MHz, FCC Part 15.247 hopping (default)
  Ham33 = 1,   // 902-928 MHz, Part 97 amateur: same channels, station ID required
  Ham70 = 2,   // 70 cm, Part 97 amateur: 10 channels 433.1-434.9 MHz, station ID required
};

enum class StationId : uint8_t { Lora = 0, Cw = 1, Fsk = 2, Both = 3 };

struct Settings {
  char call[11];          // net call sign, seeds the hop sequence (independent mode)
  char hopGroup[11];      // orthogonal mode: shared group call seeds the hops ("" = independent)
  uint8_t netNum;         // orthogonal mode: this net's number in the group, 0-9 (12 channels apart)
  uint8_t nodeId;         // 0..N-1 (slot owner id)
  uint8_t channel;        // 0..126: channel when not hopping, and the time acquisition channel
  uint16_t slots;         // N, slots per frame (2..256)
  bool hop;               // TDMA + frequency hopping on/off
  int8_t powerDbm;
  TimeMode timeMode;
  uint16_t testIntervalMs;
  char name[9];           // display name, up to 8 characters
  NetMode netMode;
  uint16_t listenSec;     // how long to listen for a manager before starting a net
  int8_t gpsRx;           // ESP32 pin that receives GPS TX (NMEA in)
  int8_t gpsTx;           // ESP32 pin that drives GPS RX, -1 = not wired
  int8_t gpsPps;          // GPS PPS input, -1 = not wired
  int8_t audioGainDb;     // audio output gain, -40..+30 dB
  int8_t micGainDb;       // mic gain, -10..+30 dB
  bool voiceOn;           // PTT sends Codec2 voice
  uint16_t voiceBitrate;  // Codec2 mode: 2400, 1600 or 1200
  Band band;
  StationId stationId;    // amateur bands: how the node identifies (97.119)
  uint32_t idFreqKHz;     // fixed CW/RTTY ID frequency, 0 = the fixed channel (set ch)
  uint16_t posIntervalSec;  // position report at least this often; 0 = no reports
  uint8_t posEcho;          // received reports on the terminal: 0 off, 1 line, 2 CSV
  bool posFixed;            // use the fixed position below instead of GPS
  int32_t posLatE7, posLonE7, posAltCm;
  uint8_t textRetries;      // resend an unacknowledged text up to this many times (0-5)
  int8_t lbtDbm;            // listen before talk: hold a packet if the channel is above this (0 = off)
  bool survey;              // sample idle channels for the scan report
  bool apc;                 // adaptive TX power (never above powerDbm)
  uint8_t apcMarginDb;      // adaptive power: dB above sensitivity at the farthest node
  bool powerSave;         // balloon / tracker: radio listens only when needed, CPU 80 MHz, display off
  bool bridge;            // USB serial talks $FHB frames to a Pi bridge program, no echo/prompt
  bool lightSleep;        // power save: ESP32 light sleep in slots where the radio is off (not in time mode gps)
  uint32_t base70kHz;       // 70cm: frequency of the first of the 10 channels, kHz (default 433100)
  bool narrowBw;            // 62.5 kHz bandwidth instead of 125 (needs sf 5, every node the same)
  uint8_t sf;               // spreading factor, 7 (default) or 6 / 5 (SX1262 only, every node the same)
  uint8_t blockMask[16];    // channels blocked by hand (known transmitters), bit c of byte c/8
  bool hopAdapt;            // manager skips busy channels in the hop set
  uint8_t hopBusyPct;       // a channel busy this % of quiet slots gets skipped
  bool fixedFreq;           // ham bands: TDMA on one channel (`set freq`), no hopping
  bool netMove;             // fixed frequency: the manager may move the net to a quieter channel
  bool monitor;             // show @CALL texts addressed to other nodes too
  bool ble;                 // Bluetooth LE terminal (Nordic UART Service), applied at boot
};

extern Settings g_settings;

void settingsLoad();
void settingsSave();

// First byte of SHA-256(call sign). Packets from other nets are ignored.
// Also loads the hop key (first 16 bytes of the same hash).
uint8_t netTag();
float loraBwKHz();         // 125 or 62.5
float ch70BaseMHz();       // 70cm channel 0
// Orthogonal nets: a group call is set and the band has 127 channels (not 70cm).
bool orthMode();
void recomputeNetTag();

// Name of the board function using this GPIO, or nullptr if it is free for the GPS.
const char* pinUse(int pin);

const char* bandName(Band b);
bool parseBand(const char* s, Band& out);
inline bool bandIsHam(Band b) { return b == Band::Ham33 || b == Band::Ham70; }
// Fixed-frequency TDMA (`set freq <MHz>`): every slot on the net's one channel.
// Ham bands only (Part 15.247 needs hopping on 915).
inline bool fixedFreqMode() { return g_settings.fixedFreq && bandIsHam(g_settings.band); }
// Channels a fixed-frequency net can use: 10 on 70cm, 127 on 33cm.
inline int fixedChannelCount() { return g_settings.band == Band::Ham70 ? 10 : 127; }
// The home channel (`set freq`): where newcomers and lost nodes look for the net.
inline uint8_t fixedHome() { return (uint8_t)(g_settings.band == Band::Ham70 ? g_settings.channel % 10 : g_settings.channel); }
// Part 97 needs the operator's call sign: the default N-XXXX name doesn't count.
// Station ID on the amateur bands. LoRa: the call sign in an ALIVE packet.
// Cw / Fsk / Both: also a CW (20 wpm) and/or RTTY (45 baud, 170 Hz shift, ITA2)
// "DE <mycall>" on a fixed frequency, so anyone can read it on an SDR.
const char* stationIdName(StationId s);
bool parseStationId(const char* s, StationId& out);
float idFreqMHz();            // the frequency the CW/RTTY ID goes out on
bool idFreqValid(uint32_t khz, Band b);
bool myCallIsSet();          // mycall is set and has the shape of an amateur call sign
bool looksLikeCall(const char* c);

const char* timeModeName(TimeMode m);
bool parseTimeMode(const char* s, TimeMode& out);
