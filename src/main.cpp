// FH-TDMA LoRa node firmware.
// Step 1: terminal and radio. Step 2: TDMA slots and hopping. Step 3: net manager.
// 0.4: audio front end (INMP441 mic, sigma-delta out, PTT) for Codec2 voice.

#include <Arduino.h>
#include "app.h"
#include "audio.h"
#include "voice.h"
#include "config.h"
#include "display.h"
#include "gps.h"
#include "net.h"
#include "pmu.h"
#include "pos.h"
#include "msg.h"
#include "bridge.h"
#include "ble.h"
#include "apc.h"
#include "radio.h"
#include "settings.h"
#include "terminal.h"
#include "survey.h"
#include "timebase.h"
#include "timesrc.h"
#include "wdt.h"

// Boot trace: each step prints before it runs, so a hang shows where it stopped.
static void step(const char* what) {
  Serial.printf("boot: %s\r\n", what);
  Serial.flush();
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.printf("\r\nFH-TDMA %s starting\r\n", FW_VERSION);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LED_OFF);
  // No randomSeed(): with a seed, Arduino-ESP32's random() switches from the
  // hardware RNG to rand(), whose state is per FreeRTOS task. Only this task
  // would be seeded, and every board's radio task would draw the same numbers
  // (identical beacon skips: two time sources never hear each other).

  // Safe mode: hold PRG (GPIO0) through reset to skip GPS and audio setup.
  pinMode(0, INPUT_PULLUP);
  bool safe = digitalRead(0) == LOW;
  if (safe) Serial.print("SAFE MODE (PRG held): GPS and audio not started\r\n");

  step("pmu");
  pmu::begin();
#if defined(BOARD_TBEAM)
  Serial.printf("boot: pmu %s\r\n", pmu::name());
#endif
  step("settings");
  settingsLoad();
  step("net");
  net::begin();
  step("timebase");
  timebase::begin();
  timesrc::begin();
  if (!safe) {
    Serial.printf("boot: gps (rx %d, tx %d, pps %d)\r\n", g_settings.gpsRx, g_settings.gpsTx, g_settings.gpsPps);
    Serial.flush();
    gps::begin();
  }
  wdt::begin();
  step("radio");
  if (!radio::begin()) {
    Serial.print("Radio not found. Check the board type and LoRa pins in include/config.h.\r\n");
  }
  step("app");
  app::begin();
  bridge::begin();
  step("display");
  display::begin();
  if (!safe) {
    step("voice");
    voice::begin();
    step("audio");
    audio::begin();
  }
  step("ble");
  ble::begin();
  step("done");
  terminal::begin();
  enableLoopWDT();  // loop() must come round within WDT_TIMEOUT_S (wdt.h)
}

void loop() {
  gps::loop();
  radio::loop();
  timesrc::loop();
  net::loop();
  app::loop();
  pos::loop();
  msg::loop();
  bridge::loop();
  apc::loop();
  terminal::loop();
  ble::loop();
  survey::loop();
  display::loop();
  audio::loop();
  voice::loop();
  // Power save: CPU at 80 MHz (only with voice off: Codec2 needs the speed), and
  // let the idle task run between passes instead of spinning.
  static int8_t cpuSave = -1;
  bool want = g_settings.powerSave && !g_settings.voiceOn;
  if (want != cpuSave) {
    cpuSave = want;
    setCpuFrequencyMhz(want ? 80 : 240);
  }
  if (g_settings.powerSave) delay(4);
}
