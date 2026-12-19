#include "radio.h"
#include "voice.h"
#include "config.h"
#include "hopseq.h"
#include "msg.h"
#include "net.h"
#include "packet.h"
#include "settings.h"
#include "timebase.h"
#include "timesrc.h"
#include <RadioLib.h>
#include <SPI.h>
#include <esp_timer.h>
#include "terminal.h"
#include "ble.h"
#include "wdt.h"
#include <esp_sleep.h>
#if defined(BOARD_HELTEC_V3)
#include <soc/soc.h>
#include <soc/usb_serial_jtag_reg.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

namespace radio {

#ifdef RADIO_SX1262
static SX1262 s_radio = new Module(PIN_LORA_CS, PIN_LORA_DIO1, PIN_LORA_RST, PIN_LORA_BUSY);
#else
static SX1276 s_radio = new Module(PIN_LORA_CS, PIN_LORA_DIO0, PIN_LORA_RST, PIN_LORA_DIO1);
#endif

// ---------------------------------------------------------------------------
// Shared state

struct TxItem {
  uint8_t buf[PKT_MAX_LEN];
  uint8_t len;
  int8_t stampOffset;
};

struct RxItem {
  uint8_t buf[PKT_MAX_LEN];
  uint8_t len;
  RxInfo info;
};

static QueueHandle_t s_txQueue;
static QueueHandle_t s_rxQueue;
static TaskHandle_t s_task;

static volatile int64_t s_irqLocalUs = 0;
static volatile bool s_irq = false;

static RxHandler s_handler = nullptr;
static volatile SlotFiller s_filler = nullptr;
static Counters s_counters = {};

static volatile int16_t s_pendingChannel = -1;  // set from main loop, applied by task
static volatile int16_t s_pendingPower = -100;
static int8_t s_powerNow = 0;
static volatile int8_t s_pendingSf = 0;
static volatile bool s_pendingBw = false;
static int64_t s_listenAllUntil = 0;  // power save: hear every slot until then (ACKs, after a text)  // power applied by setPower (adaptive); 0 = `set power`

static volatile bool s_hopping = false;
static volatile bool s_unslottedBlocked = false;
static volatile int64_t s_curSlot = -1;
static volatile uint8_t s_curChannel = 0;
static volatile int32_t s_txLatencyUs = 0;
static bool s_haveLatency = false;
static volatile int64_t s_lastOwnTxSlot = -1000000;

// ---------------------------------------------------------------------------
// Radio helpers (radio task only)

enum class State { Idle, Rx, Tx };
static State s_state = State::Idle;
static int64_t s_txStampLocal = 0;
static uint8_t s_txLen = 0;

static void IRAM_ATTR onRadioIrq() {
  s_irqLocalUs = esp_timer_get_time();
  s_irq = true;
  BaseType_t woken = pdFALSE;
  if (s_task) vTaskNotifyGiveFromISR(s_task, &woken);
  if (woken) portYIELD_FROM_ISR();
}

float channelMHz(uint8_t ch) {
  if (g_settings.band == Band::Ham70) return ch70BaseMHz() + CH_STEP_MHZ * (ch % CH70_COUNT);
  return CH_BASE_MHZ + CH_STEP_MHZ * ch;
}

static void startRx() {
  int st = s_radio.startReceive();
  s_state = (st == RADIOLIB_ERR_NONE) ? State::Rx : State::Idle;
}

static int configLoRa(bool boot);
static bool s_svExclude = false;   // we sent, or heard our own net
static int16_t setFreq(uint8_t ch) {
#ifdef RADIO_SX1262
  return s_radio.setFrequency(channelMHz(ch), true);  // image calibrated once at boot
#else
  return s_radio.setFrequency(channelMHz(ch));
#endif
}

// Retune, checked. A failed setFrequency is retried once from standby; if that
// fails too the radio may be anywhere, so the caller keeps the slot silent, and
// after 3 failed retunes in a row the radio is set up again from scratch.
static uint8_t s_tuneFailRun = 0;
static bool tune(uint8_t ch) {
  int16_t st = setFreq(ch);
  if (st != RADIOLIB_ERR_NONE) {
    s_counters.retuneRetry++;
    s_radio.standby();
    s_state = State::Idle;
    st = setFreq(ch);
  }
  if (st == RADIOLIB_ERR_NONE) {
    s_curChannel = ch;
    s_tuneFailRun = 0;
    return true;
  }
  s_counters.retuneFail++;
  s_svExclude = true;  // whatever we hear says nothing about this channel
  if (++s_tuneFailRun >= 3) {
    s_tuneFailRun = 0;
    s_counters.radioResets++;
    s_state = State::Idle;
    if (configLoRa(false) == RADIOLIB_ERR_NONE && setFreq(ch) == RADIOLIB_ERR_NONE) {
      s_curChannel = ch;
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Idle-time channel survey and listen-before-talk
//
// While hopping, every slot is sampled 3 times (instantaneous RSSI) on its hop
// channel. Slots where this node transmitted or heard a packet of its own net
// don't count; the rest show what else is on each channel. A packet from
// another net (other LoRa users) marks the slot busy whatever its level.
// Before sending in its own slot a node checks the channel once more and
// holds the packet for its next slot if the level is above `set lbt`.

static ChanStat s_chan[127];
static uint8_t s_monNext = 0;      // fixed frequency: next channel to monitor
static float s_svMax = -200.0f;
static uint8_t s_svN = 0;          // samples taken this slot
static bool s_svForeign = false;   // heard another net's packet
static uint8_t s_svCh = 0;
// Readings at 1/4, 5/8 and 7/8 of the slot: all inside it, where another
// user's packet would be on the air.
static const int32_t SV_AT_US[3] = {SLOT_US / 4, SLOT_US * 5 / 8, SLOT_US * 7 / 8};

static float instRssi() {
#ifdef RADIO_SX1262
  return s_radio.getRSSI(false);
#else
  return s_radio.getRSSI(false, true);
#endif
}

static bool lbtBusy(float dbm) { return g_settings.lbtDbm != 0 && dbm > g_settings.lbtDbm; }

// Busy threshold for the survey: the LBT level, or -90 dBm with LBT off.
static float surveyThreshold() { return g_settings.lbtDbm != 0 ? g_settings.lbtDbm : -90.0f; }

// Radio task, at the start of a slot we may send in: about 1.5 ms of
// listening on the new channel, then one RSSI reading.
static bool channelClear(int64_t slotStartNet) {
  if (g_settings.lbtDbm == 0) return true;
  while (timebase::nowUs() < slotStartNet + 1500) {
  }
  float r = instRssi();
  if (!lbtBusy(r)) return true;
  s_counters.lbtHeld++;
  if (s_svN == 0 || r > s_svMax) s_svMax = r;
  s_svN++;
  return false;
}

static void surveyCommit(bool slotEnded = true) {
  if (slotEnded && s_hopping && g_settings.survey) {
    if (!s_svN) s_counters.svNoReading++;
    else if (s_svExclude) s_counters.svOwnNet++;
    else s_counters.svMeasured++;
  }
  if (s_svN && !s_svExclude && s_svCh < 127) {
    // 70 cm: hop channels share 10 frequencies, so count by frequency.
    ChanStat& c = s_chan[g_settings.band == Band::Ham70 ? s_svCh % CH70_COUNT : s_svCh];
    if (c.slots == 0) c.avgDbm = c.peakDbm = s_svMax;
    c.slots++;
    if (s_svForeign || s_svMax > surveyThreshold()) c.busy++;
    if (s_svForeign) c.foreign++;
    c.avgDbm += (s_svMax - c.avgDbm) / (c.slots < 16 ? c.slots : 16);
    if (s_svMax > c.peakDbm) c.peakDbm = s_svMax;
    if (fixedFreqMode() && c.slots >= 400) {  // fixed frequency: about the last 200-400 samples count
      c.slots /= 2;
      c.busy /= 2;
      c.foreign /= 2;
    }
  }
  s_svN = 0;
  s_svMax = -200.0f;
  s_svExclude = false;
  s_svForeign = false;
}

uint32_t airtimeUs(size_t len) { return (uint32_t)s_radio.getTimeOnAir(len); }

static volatile bool s_idBlocked = false;
bool txBlockedNoCall() { return s_idBlocked; }
bool txBlockedUnslotted() { return s_unslottedBlocked; }

// Part 97 station ID (97.119): on the ham bands every transmission is followed
// by an ID packet (ALIVE or TEST, both carry the call sign) at least every
// ID_MAX_MS while transmitting, and once traffic stops for ID_END_MS.
static const uint32_t ID_MAX_MS = 9 * 60 * 1000;
static const uint32_t ID_END_MS = 20 * 1000;
static uint32_t s_lastIdMs = 0;
static uint32_t s_lastOtherTxMs = 0;
static bool s_txSinceId = false;

static volatile bool s_mgrIdAnnounced = false;  // our manager beacon said "ID pause next"

static bool idDue() {
  if (!bandIsHam(g_settings.band) || !s_txSinceId) return false;
  uint32_t now = millis();
  return now - s_lastIdMs >= ID_MAX_MS || now - s_lastOtherTxMs >= ID_END_MS;
}

bool rfIdWanted() { return idDue() && g_settings.stationId != StationId::Lora; }
static void sendRfId();

static void startTx(TxItem& it) {
  // Part 97: no transmitting until this node has the operator's call sign.
  if (bandIsHam(g_settings.band) && !myCallIsSet()) {
    s_idBlocked = true;
    return;
  }
  s_idBlocked = false;
  int64_t now = timebase::localUs();
  if (it.stampOffset >= 0 && it.stampOffset + 8 <= it.len) {
    int64_t endLocal = now + airtimeUs(it.len) + s_txLatencyUs;
    putI64(it.buf + it.stampOffset, timebase::toNetwork(endLocal));
  }
  s_txStampLocal = now;
  s_txLen = it.len;
  int st = s_radio.startTransmit(it.buf, it.len);
  if (st == RADIOLIB_ERR_NONE) {
    s_state = State::Tx;
    s_svExclude = true;  // this slot says nothing about other users
    digitalWrite(PIN_LED, LED_ON);
    uint8_t ty = it.len ? (it.buf[0] & 0x3F) : 0;
    s_counters.txByType[pktTypeIndex(ty)]++;
    if (ty == PKT_TEXT && it.len >= PKT_HEADER_LEN) msg::onTxStart(ty, (uint16_t)(it.buf[4] | (it.buf[5] << 8)), it.buf[3]);
    if (g_settings.stationId == StationId::Lora && (ty == PKT_ALIVE || ty == PKT_TEST || ty == PKT_POS)) {
      s_lastIdMs = millis();
      s_txSinceId = false;
    } else {
      s_lastOtherTxMs = millis();
      s_txSinceId = true;
      // Power save: stay awake for the ACKs of a text (two frames and a bit).
      if (ty == PKT_TEXT && s_hopping) s_listenAllUntil = s_curSlot + 2 * (int64_t)net::currentN() + 4;
    }
  } else {
    s_counters.txFail++;
    startRx();
  }
}

static volatile bool s_inSurvey = false;
static volatile bool s_scouting = false;
static volatile uint32_t s_scoutMs = 0;    // wanted: scout this long (0 = no)
static int64_t s_scoutUntil = 0;            // local us

static void handleIrq() {
  if (!s_irq) return;
  s_irq = false;
  if (s_inSurvey && s_state == State::Rx) return;  // drive survey: packets on the way are ignored
  int64_t t = s_irqLocalUs;
  if (s_state == State::Tx) {
    s_radio.finishTransmit();
    digitalWrite(PIN_LED, LED_OFF);
    s_counters.txOk++;
    // Self-calibrate: how much longer than the computed airtime did it take
    // from stamping to TX done? Covers SPI, mode switching and PA ramp.
    int32_t measured = (int32_t)(t - s_txStampLocal - airtimeUs(s_txLen));
    if (measured > -2000 && measured < 20000) {
      if (!s_haveLatency) {
        s_txLatencyUs = measured;
        s_haveLatency = true;
      } else {
        s_txLatencyUs = s_txLatencyUs + (measured - s_txLatencyUs) / 4;
      }
    }
    startRx();
  } else if (s_state == State::Rx) {
    RxItem it;
    size_t len = s_radio.getPacketLength();
    if (len > sizeof(it.buf)) len = sizeof(it.buf);
    int st = s_radio.readData(it.buf, len);
    it.len = (uint8_t)len;
    it.info.rssi = s_radio.getRSSI();
    it.info.snr = s_radio.getSNR();
    it.info.rxDoneLocalUs = t;
    it.info.slot = s_hopping ? s_curSlot : -1;
    it.info.channel = s_curChannel;
    it.info.scout = s_scouting;
    startRx();
    if (st == RADIOLIB_ERR_NONE) {
      s_counters.rxOk++;
      if (len >= 2 && it.buf[1] != netTag()) s_svForeign = true;
      else s_svExclude = true;
      xQueueSend(s_rxQueue, &it, 0);
    } else {
      s_counters.rxCrc++;
      s_svExclude = true;  // could have been ours
    }
  }
}

static void applyPending() {
  int16_t ch = s_pendingChannel;
  if (ch >= 0) {
    s_pendingChannel = -1;
    if (!s_hopping) {
      tune((uint8_t)ch);
      startRx();
    }
  }
  int8_t sf = s_pendingSf;
  if (sf) {
    s_pendingSf = 0;
    s_radio.setSpreadingFactor((uint8_t)sf);
    if (s_state != State::Tx) startRx();
  }
  if (s_pendingBw) {  // after SF: 62.5 kHz only fits a slot at SF5
    s_pendingBw = false;
    s_radio.setBandwidth(loraBwKHz());
    if (s_state != State::Tx) startRx();
  }
  int16_t p = s_pendingPower;
  if (p != -100) {
    s_pendingPower = -100;
    s_powerNow = (int8_t)p;
    s_radio.setOutputPower((int8_t)p);
    if (s_state != State::Tx) startRx();
  }
}

// Light sleep (set lightsleep, with power save) in a slot where the radio is
// off: the whole chip stops until a timer wakes it LS_WAKE_US before the next
// slot. Never in time mode gps (the PPS edge must be timed by a running CPU),
// with voice on (I2S), or within 2 min of boot or of the last byte typed, so
// that a USB terminal lost to sleep can be won back by rebooting.
static const int64_t LS_MIN_US = 15000, LS_WAKE_US = 4000;
static int64_t s_asleepSlot = -1;  // slot with the radio in standby (power save)
static const uint32_t LS_QUIET_MS = 120000;
static bool lightSleepOk() {
  if (!g_settings.powerSave || !g_settings.lightSleep || g_settings.voiceOn) return false;
  if (ble::running()) return false;  // Bluetooth keeps the radio controller awake
  if (g_settings.timeMode == TimeMode::Gps || timebase::source() == timebase::Src::Pps) return false;
  uint32_t now = millis(), typed = terminal::lastInputMs();
  if (now < LS_QUIET_MS) return false;
  if (typed && now - typed < LS_QUIET_MS) return false;
  return !voice::floorBusy() && !voice::transmitting();
}

// Wait until the radio interrupts or the local clock reaches untilLocal.
static void waitUntil(int64_t untilLocal) {
  int64_t left = untilLocal - timebase::localUs();
  if (left > 2500) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((left - 1500) / 1000));
    return;
  }
  while (!s_irq && timebase::localUs() < untilLocal) {
  }
}

static bool fillFromQueueOrFiller(SlotKind kind, int64_t slot, TxItem& it, bool& fromQueue) {
  fromQueue = false;
  if (kind == SlotKind::Own && xQueueReceive(s_txQueue, &it, 0) == pdTRUE) {
    fromQueue = true;
    return true;
  }
  SlotFiller f = s_filler;
  if (!f) return false;
  int stamp = -1;
  size_t n = f(kind, slot, it.buf, sizeof(it.buf), stamp);
  if (!n) return false;
  it.len = (uint8_t)n;
  it.stampOffset = (int8_t)stamp;
  return true;
}

// ---------------------------------------------------------------------------
// The TDMA task

static void runUnslotted() {
  if (s_hopping) {
    s_hopping = false;
    s_curSlot = -1;
    tune(g_settings.channel);
    startRx();
  }
  if (s_state == State::Idle) startRx();
  // With hopping on, a node waiting for time sync only listens. On the 915
  // band a fixed channel isn't a hopping system (Part 15.247), so unslotted
  // transmit is for the amateur bands only.
  bool mayTx = (!g_settings.hop || g_settings.timeMode == TimeMode::Local) && bandIsHam(g_settings.band);
  s_unslottedBlocked = (!g_settings.hop || g_settings.timeMode == TimeMode::Local) && !bandIsHam(g_settings.band);
  if (s_state == State::Rx && mayTx && idDue() && g_settings.stationId != StationId::Lora) {
    sendRfId();
    tune(g_settings.channel);
    startRx();
    return;
  }
  if (s_state == State::Rx && mayTx) {
    TxItem it;
    SlotFiller f = s_filler;
    int stamp = -1;
    size_t n = 0;
    if (idDue() && f && (n = f(SlotKind::Id, -1, it.buf, sizeof(it.buf), stamp)) > 0) {
      it.len = (uint8_t)n;
      it.stampOffset = (int8_t)stamp;
      startTx(it);
    } else if (xQueueReceive(s_txQueue, &it, 0) == pdTRUE) {
      if (g_settings.lbtDbm != 0 && lbtBusy(instRssi())) {
        s_counters.lbtHeld++;
        xQueueSendToFront(s_txQueue, &it, 0);  // channel busy: try again in a moment
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20 + random(0, 60)));
        return;
      }
      startTx(it);
    }
  }
  ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
}

static void runSlotted() {
  s_unslottedBlocked = false;
  static TxItem pending;
  static bool havePending = false;
  static bool pendingFromQueue = false;
  static bool pendingOwn = false;
  static bool pendingBeacon = false;
  static int64_t txAtNet = 0;

  int64_t now = timebase::nowUs();
  int64_t slot = now / SLOT_US;
  // A small backward time correction must not run the previous slot again
  // (it could transmit twice); stay in the current slot until time catches up.
  if (s_hopping && slot < s_curSlot && s_curSlot - slot <= 2) slot = s_curSlot;
  int64_t slotStart = slot * SLOT_US;

  if (!s_hopping || slot != s_curSlot) {
    // An interrupt that came in at the end of the last slot belongs to it.
    if (s_irq) handleIrq();
    // CW/RTTY station ID: a manager waits until its beacon has announced the pause,
    // so deputies don't take over while it is off the slot schedule.
    if (rfIdWanted() && s_state != State::Tx && (net::role() != net::Role::Manager || s_mgrIdAnnounced)) {
      sendRfId();
      s_hopping = false;  // retune at the next slot
      return;
    }
    surveyCommit();  // the slot that just ended
    s_hopping = true;
    s_curSlot = slot;
    digitalWrite(PIN_SLOT_DEBUG, HIGH);
    int64_t pulseStart = esp_timer_get_time();
    if (s_state == State::Tx) {  // previous TX ran past the slot end
      s_counters.txOverrun++;
      digitalWrite(PIN_LED, LED_OFF);
      s_radio.standby();  // stop it cleanly before retuning
      s_state = State::Idle;
    }
    // Time sync slots (time mode auto) stay on the hop schedule (equal channel use,
    // 15.247): every SYNC_PERIOD-th slot, plus the one slot per 127-slot epoch whose
    // hop channel is the acquisition channel, where unsynced nodes are listening. A managed
    // net's beacon (position 0) keeps that one.
    // Fixed frequency (set freq): no hop code; the net's channel, with the home
    // channel for some beacons and sync slots (net::slotChannel).
    bool fixed = fixedFreqMode();
    uint8_t hopCh = fixed ? 0 : hopseq::channel(slot, orthMode() ? g_settings.netNum : 0);
    bool syncSlot = g_settings.timeMode == TimeMode::Auto && (slot % SYNC_PERIOD == 0 ||
                               (!fixed && hopCh == g_settings.channel && net::position(slot) != 0));
    if (fixed) hopCh = net::slotChannel(slot, syncSlot);
    bool tuned = tune(hopCh);
    startRx();
    s_svCh = hopCh;
    while (esp_timer_get_time() - pulseStart < 100) {}  // at least 100 us wide, easy to catch
    digitalWrite(PIN_SLOT_DEBUG, LOW);

    havePending = false;
    pendingFromQueue = false;
    pendingOwn = false;
    pendingBeacon = false;
    if (!tuned) {
      // Retune failed: we may not be on this slot's channel, so stay silent.
    } else if (!fixed && !hopseq::txAllowed(slot)) {
      // Adaptive hop set: a skipped channel's slot with no safe substitute
      // (dwell limit) stays silent; just listen.
    } else if (syncSlot) {
      if (timesrc::beaconing()) {
        // Two sources beacon in the same sync slot and can never hear each other.
        // Listen instead in about 1 sync slot in 8 (never two in a row, so
        // followers don't lose sync) so a second source gets noticed (timesrc).
        static bool skippedLast = false;
        bool skip = !skippedLast && random(0, 8) == 0;
        skippedLast = skip;
        if (!skip) havePending = fillFromQueueOrFiller(SlotKind::Sync, slot, pending, pendingFromQueue);
      }
    } else {
      size_t len = 0;
      net::SlotUse use = net::planSlot(slot, pending.buf, sizeof(pending.buf), len);
      // Voice floor: the talker sends in every slot except the manager's beacon
      // slot (position 0 in a managed net); everyone else stays quiet meanwhile.
      bool beaconSlot = use == net::SlotUse::Beacon ||
                        (net::role() != net::Role::Static && net::position(slot) == 0);
      bool talkSlot = voice::transmitting() && !beaconSlot && !voice::yieldsSlot(slot);
      bool txChance = use == net::SlotUse::Own || talkSlot;
      SlotFiller f = s_filler;
      int idStamp = -1;
      size_t idLen = 0;
      if (txChance && idDue() && g_settings.stationId == StationId::Lora && f && (idLen = f(SlotKind::Id, slot, pending.buf, sizeof(pending.buf), idStamp)) > 0) {
        // Station ID takes this slot (costs one voice frame every few minutes).
        if (idLen >= PKT_HEADER_LEN) pending.buf[2] = net::myAddr();
        pending.len = (uint8_t)idLen;
        pending.stampOffset = (int8_t)idStamp;
        havePending = true;
        pendingOwn = use == net::SlotUse::Own;
        use = net::SlotUse::None;
      } else if (talkSlot) {
        size_t vlen = voice::fillSlot(pending.buf, sizeof(pending.buf));
        if (vlen >= PKT_HEADER_LEN) pending.buf[2] = net::myAddr();
        pending.len = (uint8_t)vlen;
        pending.stampOffset = -1;
        havePending = vlen > 0;
        use = net::SlotUse::None;
      } else if (voice::floorBusy() && use != net::SlotUse::Beacon &&
                 !(use == net::SlotUse::Own && voice::listenerWindow(slot))) {
        use = net::SlotUse::None;
      }
      // Listen before talk: if someone else is on this slot's channel right now,
      // stay quiet and keep everything for our next slot. The manager's beacon,
      // time sync beacons, voice and station ID are sent regardless.
      if ((use == net::SlotUse::Own || use == net::SlotUse::Borrowed || use == net::SlotUse::Scheduled) &&
          !channelClear(slotStart)) {
        use = net::SlotUse::None;  // a JOIN or DIRECTORY packet is simply sent again later
      }
      if (use == net::SlotUse::Own) {
        havePending = fillFromQueueOrFiller(SlotKind::Own, slot, pending, pendingFromQueue);
        if (havePending && pending.len >= PKT_HEADER_LEN) {
          pending.buf[2] = net::myAddr();  // source = the address we hold now
          pendingOwn = true;
        }
      } else if (use == net::SlotUse::Borrowed) {
        // Granted free position: only for the next queued text fragment.
        TxItem head;
        if (xQueuePeek(s_txQueue, &head, 0) == pdTRUE && head.len >= PKT_HEADER_LEN &&
            (head.buf[0] & 0x3F) == PKT_TEXT && xQueueReceive(s_txQueue, &pending, 0) == pdTRUE) {
          pending.buf[2] = net::myAddr();
          havePending = true;
          pendingFromQueue = true;
        }
      } else if (use == net::SlotUse::Beacon || use == net::SlotUse::Scheduled) {
        pendingBeacon = use == net::SlotUse::Beacon;
        pending.len = (uint8_t)len;
        pending.stampOffset = -1;
        havePending = len > 0;
      }
    }
    txAtNet = slotStart + GUARD_US / 2;
    s_counters.slots++;
    // Power save (balloon / tracker): with nothing to send, listen only where it
    // matters: the manager's beacon (position 0), time sync slots, every slot of
    // one frame in 8 (positions, directory, power reports), and the ACK window
    // after a text. A manager, or a node still joining, always listens.
    if (g_settings.powerSave && !havePending && !syncSlot && slot >= s_listenAllUntil) {
      net::Role r = net::role();
      bool keep = r == net::Role::Manager || r == net::Role::Joining || r == net::Role::Listen;
      int p = net::position(slot);
      uint16_t n = net::currentN();
      if (r != net::Role::Static && p == 0) keep = true;
      if (n && ((slot - (p < 0 ? 0 : p)) / n) % 8 == 0) keep = true;
      if (voice::floorBusy() || voice::transmitting()) keep = true;
      if (!keep) {
        s_radio.standby();
        s_state = State::Idle;
        s_counters.slotsAsleep++;
        s_asleepSlot = slot;
      }
    }
    // Fixed frequency: in a free position, listen to another channel instead
    // and survey it, so the manager knows where the net could move.
    if (fixed && !havePending && !syncSlot && s_state == State::Rx && !voice::floorBusy() &&
        !voice::transmitting() && net::monitorSlot(slot)) {
      int cnt = fixedChannelCount();
      uint8_t cur = net::fixedChannel();
      for (int i = 0; i < cnt; i++) {
        s_monNext = (uint8_t)((s_monNext + 1) % cnt);
        if (s_monNext != cur) break;
      }
      if (s_monNext != cur && tune(s_monNext)) {
        startRx();
        s_svCh = s_monNext;
        s_counters.monitorSlots++;
      }
    }
  }

  if (havePending && now >= txAtNet && s_state == State::Rx) {
    // Must finish G/2 before the slot ends.
    int64_t latest = slotStart + SLOT_US - GUARD_US / 2 - airtimeUs(pending.len) - s_txLatencyUs;
    if (now <= latest) {
      if (pendingBeacon && net::beaconAnnouncesId(pending.buf, pending.len)) s_mgrIdAnnounced = true;
      startTx(pending);
      if (pendingOwn) s_lastOwnTxSlot = slot;
    } else {
      s_counters.txLate++;
      if (pendingFromQueue) xQueueSendToFront(s_txQueue, &pending, 0);  // retry text next own slot
    }
    havePending = false;
  }

  // Survey samples while listening.
  int64_t nextNet = havePending ? txAtNet : (slot + 1) * SLOT_US;
  if (g_settings.survey && s_svN < 3 && s_state == State::Rx) {
    int64_t at = slotStart + SV_AT_US[s_svN];
    if (now >= at) {
      float r = instRssi();
      if (s_svN == 0 || r > s_svMax) s_svMax = r;
      s_svN++;
      if (s_svN < 3) at = slotStart + SV_AT_US[s_svN];
    }
    if (s_svN < 3 && at < nextNet && at > now) nextNet = at;
  }
  if (s_asleepSlot == slot && s_state == State::Idle && !havePending && lightSleepOk()) {
    int64_t left = nextNet - timebase::nowUs();
    if (left >= LS_MIN_US) {
      int64_t t0 = esp_timer_get_time();
      esp_sleep_enable_timer_wakeup((uint64_t)(left - LS_WAKE_US));
      esp_light_sleep_start();  // esp_timer keeps counting (corrected from the RTC clock)
      s_counters.lightSleepMs += (uint32_t)((esp_timer_get_time() - t0) / 1000);
    }
  }
  waitUntil(timebase::localUs() + (nextNet - timebase::nowUs()));
}

// ---------------------------------------------------------------------------
// Drive survey (survey.cpp prints it)

static volatile bool s_surveyWanted = false;
static portMUX_TYPE s_dsMux = portMUX_INITIALIZER_UNLOCKED;
static SweepStat s_ds[SURVEY_MAX];
static uint32_t s_dsSweeps = 0;
static int s_dsIdx = 0;
static const float PROBE_MHZ[SURVEY_PROBES] = {871.5f, 881.5f, 891.5f, 929.6f, 930.6f, 931.6f};
static const int DS_SAMPLES = 16;

float surveyProbeMHz(int i) { return (i >= 0 && i < SURVEY_PROBES) ? PROBE_MHZ[i] : 0.0f; }
int surveyChannels() { return fixedChannelCount(); }
int surveyProbes() { return g_settings.band == Band::Ham70 ? 0 : SURVEY_PROBES; }
void setSurvey(bool on) {
  s_surveyWanted = on;
  if (s_task) xTaskNotifyGive(s_task);
}
bool surveyRunning() { return s_inSurvey; }

uint32_t takeSurvey(SweepStat* out) {
  portENTER_CRITICAL(&s_dsMux);
  memcpy(out, s_ds, sizeof(s_ds));
  memset(s_ds, 0, sizeof(s_ds));
  uint32_t n = s_dsSweeps;
  s_dsSweeps = 0;
  portEXIT_CRITICAL(&s_dsMux);
  return n;
}

static void waitTxDone(uint32_t ms) {
  int64_t until = timebase::localUs() + (int64_t)ms * 1000;
  while (s_state == State::Tx && timebase::localUs() < until) {
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
    handleIrq();
  }
}

static void enterSurvey() {
  waitTxDone(300);  // let a packet on the air finish
  if (s_state == State::Tx) {
    s_radio.standby();
    s_state = State::Idle;
    digitalWrite(PIN_LED, LED_OFF);
  }
  xQueueReset(s_txQueue);
  s_hopping = false;
  s_curSlot = -1;
  surveyCommit(false);  // drop the idle-time survey's unfinished slot
  // Part 97: the survey sends nothing, so give the end-of-traffic ID now.
  if (bandIsHam(g_settings.band) && s_txSinceId && myCallIsSet()) {
    if (g_settings.stationId != StationId::Lora) {
      sendRfId();
    } else {
      TxItem it;
      int stamp = -1;
      SlotFiller f = s_filler;
      size_t n = f ? f(SlotKind::Id, -1, it.buf, sizeof(it.buf), stamp) : 0;
      if (n) {
        it.len = (uint8_t)n;
        it.stampOffset = (int8_t)stamp;
        tune(g_settings.channel);
        startRx();
        startTx(it);
        waitTxDone(1000);
      }
    }
  }
  portENTER_CRITICAL(&s_dsMux);
  memset(s_ds, 0, sizeof(s_ds));
  s_dsSweeps = 0;
  portEXIT_CRITICAL(&s_dsMux);
  s_dsIdx = 0;
  s_inSurvey = true;
}

static void leaveSurvey() {
  s_inSurvey = false;
  s_irq = false;
  tune(g_settings.channel);  // back to the fixed channel; the slot schedule retunes from there
  startRx();
}

// One dwell: tune, let the receiver settle 1 ms, 16 readings 0.5 ms apart.
static void surveyDwell() {
  int nch = surveyChannels(), nall = nch + surveyProbes();
  if (s_dsIdx >= nall) s_dsIdx = 0;
  int idx = s_dsIdx;
  float mhz = idx < nch ? channelMHz((uint8_t)idx) : PROBE_MHZ[idx - nch];
#ifdef RADIO_SX1262
  int16_t st = s_radio.setFrequency(mhz, true);
#else
  int16_t st = s_radio.setFrequency(mhz);
#endif
  if (st != RADIOLIB_ERR_NONE) {  // not on that frequency: skip this reading
    s_counters.retuneFail++;
    s_radio.standby();
    s_state = State::Idle;
    s_dsIdx = idx + 1;
    return;
  }
  s_curChannel = idx < nch ? (uint8_t)idx : g_settings.channel;
  startRx();
  int32_t r[DS_SAMPLES];
  int64_t t0 = esp_timer_get_time() + 1000;
  for (int i = 0; i < DS_SAMPLES; i++) {
    while (esp_timer_get_time() < t0 + 500LL * i) {
    }
    r[i] = (int32_t)lroundf(instRssi() * 10.0f);
  }
  s_irq = false;  // a packet heard meanwhile is not wanted
  int32_t thr = (int32_t)lroundf(surveyThreshold() * 10.0f);
  int64_t sum = 0;
  uint32_t busy = 0;
  int32_t peak = r[0];
  for (int i = 0; i < DS_SAMPLES; i++) {
    sum += r[i];
    if (r[i] > thr) busy++;
    if (r[i] > peak) peak = r[i];
  }
  for (int i = 1; i < DS_SAMPLES; i++)  // sort for the median
    for (int j = i; j > 0 && r[j] < r[j - 1]; j--) {
      int32_t t = r[j]; r[j] = r[j - 1]; r[j - 1] = t;
    }
  int32_t med = (r[DS_SAMPLES / 2 - 1] + r[DS_SAMPLES / 2]) / 2;
  portENTER_CRITICAL(&s_dsMux);
  SweepStat& s = s_ds[idx < nch ? idx : 127 + (idx - nch)];
  if (s.samples == 0 || med < s.floor) s.floor = med;
  if (s.samples == 0 || peak > s.peak) s.peak = peak;
  s.samples += DS_SAMPLES;
  s.busy += busy;
  s.sum += sum;
  if (idx == nall - 1) s_dsSweeps++;
  portEXIT_CRITICAL(&s_dsMux);
  s_dsIdx = idx + 1;
  vTaskDelay(1);  // let core 0's idle task run between dwells
}

void startScout(uint32_t ms) {
  s_scoutMs = ms;
  if (s_task) xTaskNotifyGive(s_task);
}
bool scouting() { return s_scouting || s_scoutMs; }

// Radio task: one pass of scouting. Returns false once the scout is over.
static bool runScout() {
  if (!s_scouting) {
    if (s_state == State::Tx) waitTxDone(300);
    if (s_state == State::Tx) {
      s_radio.standby();
      s_state = State::Idle;
      digitalWrite(PIN_LED, LED_OFF);
    }
    surveyCommit(false);
    s_hopping = false;  // the slot schedule retunes when we come back
    s_curSlot = -1;
    s_scoutUntil = timebase::localUs() + (int64_t)s_scoutMs * 1000;
    s_scoutMs = 0;
    s_scouting = true;
    tune(g_settings.channel);
    startRx();
  }
  if (timebase::localUs() >= s_scoutUntil) {
    s_scouting = false;
    return false;
  }
  if (s_state == State::Idle) startRx();
  ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
  return true;
}

static void radioTask(void*) {
  esp_task_wdt_add(nullptr);  // reset below every pass; the longest wait is one slot
  for (;;) {
    esp_task_wdt_reset();
    handleIrq();
    applyPending();
    if (s_surveyWanted || s_inSurvey) {
      if (!s_surveyWanted) {
        leaveSurvey();
      } else {
        if (!s_inSurvey) enterSurvey();
        surveyDwell();
        continue;
      }
    }
    if ((s_scoutMs || s_scouting) && runScout()) continue;
    bool slotted = g_settings.hop && timebase::synced() && g_settings.timeMode != TimeMode::Local;
    if (slotted) runSlotted();
    else runUnslotted();
  }
}

// ---------------------------------------------------------------------------
// Public API (main loop side)

// ---------------------------------------------------------------------------
// Radio setup (boot, and again after a CW/RTTY station ID)

#ifdef RADIO_SX1262
static float s_tcxoV = LORA_TCXO_V;  // 0 once we know the module has a plain crystal
#endif

// RF switch and DIO2 setup; the chip forgets DIO2 on every begin.
static void boardRf() {
#ifdef RADIO_SX1262
#if defined(PIN_LORA_RXEN) && defined(PIN_LORA_TXEN)
  s_radio.setRfSwitchPins(PIN_LORA_RXEN, PIN_LORA_TXEN);  // MCU drives both RF switch lines
#elif defined(PIN_LORA_RXEN)
  s_radio.setRfSwitchPins(PIN_LORA_RXEN, RADIOLIB_NC);    // RX enable here, DIO2 handles TX
#endif
#ifdef LORA_DIO2_RF_SWITCH
  s_radio.setDio2AsRfSwitch(true);
#endif
#endif
}

static int configLoRa(bool boot) {
#ifdef RADIO_SX1262
  // Sync word 0x12 maps to 0x1424 on the SX126x, which talks to SX127x private networks.
  int st = s_radio.begin(channelMHz(g_settings.channel), loraBwKHz(), g_settings.sf, LORA_CR, LORA_SYNC_WORD,
                         s_powerNow ? s_powerNow : g_settings.powerDbm, LORA_PREAMBLE, s_tcxoV);
  if (st != RADIOLIB_ERR_NONE && boot && s_tcxoV != 0.0f) {
    // Some modules (E22 variants) use a plain crystal: retry without the TCXO.
    Serial.printf("Radio init with TCXO failed (code %d), retrying with crystal\r\n", st);
    s_tcxoV = 0.0f;
    st = s_radio.begin(channelMHz(g_settings.channel), loraBwKHz(), g_settings.sf, LORA_CR, LORA_SYNC_WORD,
                       s_powerNow ? s_powerNow : g_settings.powerDbm, LORA_PREAMBLE, s_tcxoV);
  }
#else
  int st = s_radio.begin(channelMHz(g_settings.channel), loraBwKHz(), g_settings.sf, LORA_CR, LORA_SYNC_WORD,
                         s_powerNow ? s_powerNow : g_settings.powerDbm, LORA_PREAMBLE);
#endif
  if (st != RADIOLIB_ERR_NONE) {
    if (boot) Serial.printf("Radio init failed, code %d\r\n", st);
    return st;
  }
  boardRf();
#ifdef RADIO_SX1262
  s_radio.setCRC(2);
  s_radio.setDio1Action(onRadioIrq);  // DIO1 signals both TX done and RX done
#else
  s_radio.setCRC(true);
  s_radio.setDio0Action(onRadioIrq, RISING);
#endif
  return st;
}

// Part 97 station ID by CW and/or RTTY on the fixed ID frequency. Blocks the
// radio task for a few seconds (this node skips those slots), then puts the
// radio back in LoRa mode.
static void sendRfId() {
  float f = idFreqMHz();
  StationId how = g_settings.stationId;
  char text[24];
  snprintf(text, sizeof(text), "DE %s", g_settings.name);
  digitalWrite(PIN_LED, LED_ON);
#ifdef RADIO_SX1262
  int st = s_radio.beginFSK(f, 4.8, 5.0, 156.2, g_settings.powerDbm, 16, s_tcxoV);
#else
  int st = s_radio.beginFSK(f, 4.8, 5.0, 125.0, g_settings.powerDbm, 16, false);
#endif
  if (st == RADIOLIB_ERR_NONE) {
    boardRf();
    if (how == StationId::Cw || how == StationId::Both) {
      MorseClient morse(&s_radio);
      if (morse.begin(f, 20) == RADIOLIB_ERR_NONE) morse.print(text);  // 20 wpm, about 4-6 s
      s_radio.standby();
      esp_task_wdt_reset();
    }
    if (how == StationId::Fsk || how == StationId::Both) {
      RTTYClient rtty(&s_radio);
      if (rtty.begin(f, 170, 45, RADIOLIB_ITA2) == RADIOLIB_ERR_NONE) {
        rtty.idle();
        delay(300);  // mark tone so decoders lock on
        rtty.print(text);
        rtty.print("\r\n");
      }
      s_radio.standby();
      esp_task_wdt_reset();
    }
    s_counters.rfIds++;
  } else {
    s_counters.txFail++;
  }
  digitalWrite(PIN_LED, LED_OFF);
  configLoRa(false);
  s_irq = false;
  s_state = State::Idle;
  s_curChannel = g_settings.channel;
  s_lastIdMs = millis();
  s_txSinceId = false;
  s_mgrIdAnnounced = false;
}

bool begin() {
#if defined(BOARD_HELTEC_V3)
  // GPIO19/20 are the S3's native USB pads (the Heltec V3 uses its CP2102 for USB).
  // The USB PHY keeps them after boot, so the slot pulse never reached GPIO19.
  // Hand both pads to the GPIO matrix (this used to happen only in audio::begin,
  // which safe mode skips).
  if (PIN_SLOT_DEBUG == 19 || PIN_SLOT_DEBUG == 20)
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
#endif
  pinMode(PIN_SLOT_DEBUG, OUTPUT);
  digitalWrite(PIN_SLOT_DEBUG, LOW);
  SPI.begin(PIN_LORA_SCK, PIN_LORA_MISO, PIN_LORA_MOSI, PIN_LORA_CS);
  if (configLoRa(true) != RADIOLIB_ERR_NONE) return false;
  s_curChannel = g_settings.channel;
  s_txQueue = xQueueCreate(8, sizeof(TxItem));
  s_rxQueue = xQueueCreate(8, sizeof(RxItem));
  startRx();
  // High priority on core 0; the Arduino loop and terminal run on core 1.
  xTaskCreatePinnedToCore(radioTask, "tdma", 6144, nullptr, configMAX_PRIORITIES - 2, &s_task, 0);
  return true;
}

void loop() {
  RxItem it;
  while (s_rxQueue && xQueueReceive(s_rxQueue, &it, 0) == pdTRUE) {
    if (s_handler) s_handler(it.buf, it.len, it.info);
  }
}

bool send(const uint8_t* data, size_t len, int stampOffset) {
  if (len > PKT_MAX_LEN || !s_txQueue) return false;
  TxItem it;
  memcpy(it.buf, data, len);
  it.len = (uint8_t)len;
  it.stampOffset = (int8_t)stampOffset;
  if (xQueueSend(s_txQueue, &it, 0) != pdTRUE) {
    s_counters.queueFull++;
    return false;
  }
  if (s_task) xTaskNotifyGive(s_task);
  return true;
}

void onReceive(RxHandler h) { s_handler = h; }
void setSlotFiller(SlotFiller f) { s_filler = f; }

bool setChannel(uint8_t ch) {
  if (ch >= CH_COUNT) return false;
  s_pendingChannel = ch;
  return true;
}

void applyBandwidth() { s_pendingBw = true; }

bool setSpreadingFactor(uint8_t sf) {
#ifdef RADIO_SX1262
  if (sf < 5 || sf > 7) return false;
#else
  if (sf != 7) return false;  // SX127x SF6 needs implicit header (fixed length): not supported
#endif
  s_pendingSf = (int8_t)sf;
  return true;
}

bool setPower(int8_t dbm) {
  if (dbm < LORA_POWER_MIN || dbm > LORA_POWER_MAX) return false;
  s_pendingPower = dbm;
  return true;
}

bool hopping() { return s_hopping; }
int64_t currentSlot() { return s_curSlot; }
uint8_t currentChannel() { return s_curChannel; }
int32_t txLatencyUs() { return s_txLatencyUs; }
void resetChannelStat(uint8_t ch) { if (ch < 127) memset(&s_chan[ch], 0, sizeof(s_chan[ch])); }
const ChanStat* channelStats() { return s_chan; }
void resetChannelStats() { memset(s_chan, 0, sizeof(s_chan)); }
int txQueueSpace() { return s_txQueue ? (int)uxQueueSpacesAvailable(s_txQueue) : 0; }
int64_t lastOwnTxSlot() { return s_lastOwnTxSlot; }
const Counters& counters() { return s_counters; }

}  // namespace radio
