#pragma once
#include <Arduino.h>
#include "packet.h"

// Radio and TDMA scheduler. A dedicated task on core 0 owns the radio.
//
// Hop on (and time synced): every T = 120 ms slot the radio retunes to the
// hop channel for that slot and listens. In slots this node owns
// (slot mod N == node id) it transmits G/2 = 5 ms after slot start: first a
// queued packet, otherwise whatever the slot filler supplies (test pings).
// In time mode auto, every SYNC_PERIOD-th slot, plus the slot in each 127-slot
// epoch that hops to the acquisition channel, is a sync slot where the net's time
// source sends its time beacon (timesrc.h). Unsynced nodes listen on the
// acquisition channel.
//
// Hop off, or local time: stays on the fixed channel and sends queued packets
// whenever the radio is free, on the amateur bands only (not 915).
namespace radio {

struct RxInfo {
  float rssi;
  float snr;
  int64_t rxDoneLocalUs;
  int64_t slot;  // -1 when not hopping
  uint8_t channel;
  bool scout;    // heard while scouting for another net's time (startScout)
};

using RxHandler = void (*)(const uint8_t* data, size_t len, const RxInfo& info);

enum class SlotKind { Own, Sync, Id };  // Id: station ID packet (slot = -1 when unslotted)
// Called from the radio task when a slot has nothing queued. Fill buf and
// return its length (0 = stay silent). Set stampOffset to the byte offset of
// an int64 time stamp to be filled in at transmit time, or leave it -1.
using SlotFiller = size_t (*)(SlotKind kind, int64_t slot, uint8_t* buf, size_t max, int& stampOffset);

bool begin();
void loop();  // call from the main loop: delivers received packets

// Scout for another net on the same call sign but on different time (time mode
// auto): leave the slot schedule for ms and listen on the acquisition channel,
// where every time source sends a beacon once per 127-slot epoch. Nothing is
// sent meanwhile; packets heard come with RxInfo.scout set.
void startScout(uint32_t ms);
bool scouting();

// Queue a packet. If stampOffset >= 0, an int64 network time stamp of the
// expected end of transmission is written there just before sending.
bool send(const uint8_t* data, size_t len, int stampOffset = -1);

void onReceive(RxHandler h);
void setSlotFiller(SlotFiller f);

bool setChannel(uint8_t ch);  // fixed / sync channel
bool setPower(int8_t dbm);
// Net-wide speed option (0.20): 7 (default), or 6 / 5 on SX1262 boards only.
// Every node of a net must use the same value.
bool setSpreadingFactor(uint8_t sf);
void applyBandwidth();  // after g_settings.narrowBw changed
float channelMHz(uint8_t ch);
bool txBlockedNoCall();  // ham band and no `set mycall`: radio refuses to transmit
bool txBlockedUnslotted();
bool rfIdWanted();  // a CW/RTTY station ID is due (ham band, stationid not lora)  // 915 band with hop off or local time: no fixed-channel transmit
uint32_t airtimeUs(size_t len);

bool hopping();             // currently running the TDMA/hop schedule
int64_t currentSlot();
uint8_t currentChannel();
int32_t txLatencyUs();      // measured time from stamp to TX start, beyond airtime
int64_t lastOwnTxSlot();    // last slot this node transmitted in one of its own slots
int txQueueSpace();         // free entries in the TX queue

struct Counters {
  uint32_t txOk, txFail, rxOk, rxCrc, queueFull, txLate, txOverrun;
  uint32_t txByType[PKT_TYPE_COUNT];  // packets started, by PktType (index 0 = unknown)
  uint32_t rfIds;        // CW/RTTY station IDs sent
  uint32_t lbtHeld;      // packets held for a later slot: channel busy (listen before talk)
  uint32_t slots, slotsAsleep;  // hopping slots, and of those with the radio in standby (power save)
  uint32_t lightSleepMs;
  uint32_t monitorSlots;  // fixed frequency: free slots spent listening to other channels
  uint32_t retuneRetry;   // setFrequency failed once (retried from standby)
  uint32_t retuneFail;    // failed again: slot kept silent
  uint32_t radioResets;   // 3 failed retunes in a row: radio set up again
  uint32_t svMeasured;    // scan survey: slots measured
  uint32_t svOwnNet;      // slots not counted: we sent, heard our own net, or a retune failed
  uint32_t svNoReading;   // slots not counted: radio wasn't listening (no RSSI reading)
};

// Idle-time survey of each hop channel (slots where our net was quiet).
struct ChanStat {
  uint32_t slots;   // slots measured
  uint32_t busy;    // of those: level above the busy threshold, or another net heard
  uint32_t foreign; // of those: a packet from another LoRa net heard
  float avgDbm;     // running average of the slot's highest reading
  float peakDbm;
};
const ChanStat* channelStats();  // 127 entries (70 cm uses the first CH70_COUNT)
void resetChannelStats();
void resetChannelStat(uint8_t ch);
const Counters& counters();

// Drive survey (`survey on`): the radio leaves the TDMA schedule, sends
// nothing, and sweeps every channel of the band, plus out-of-band probes on
// the 915 / 33 cm bands (cell 850 downlink, paging 929-932). Each dwell is
// about 10 ms: 16 instantaneous RSSI readings. Levels in tenths of a dBm.
struct SweepStat {
  uint32_t samples;  // RSSI readings
  uint32_t busy;     // of those: above the busy threshold
  int64_t sum;       // for the average
  int32_t floor;     // lowest dwell median: the quiet noise floor
  int32_t peak;      // highest reading
};
static const int SURVEY_PROBES = 6;   // 3 in the cell 850 downlink, then 3 paging
static const int SURVEY_MAX = 127 + SURVEY_PROBES;
float surveyProbeMHz(int i);
int surveyChannels();                 // band channels swept (127, or 10 on 70 cm)
int surveyProbes();                   // probes swept (0 on 70 cm)
void setSurvey(bool on);
bool surveyRunning();                 // radio is sweeping now
// Copy what was measured since the last call into out (SURVEY_MAX entries:
// channels, then probes) and start over. Returns the sweeps completed.
uint32_t takeSurvey(SweepStat* out);

}  // namespace radio
