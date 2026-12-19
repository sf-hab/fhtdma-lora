#pragma once
// Board pins and radio defaults. Check the pins against your board revision.

#if defined(BOARD_HELTEC_V3)
// ---- Heltec WiFi LoRa 32 V3 / V3.2 (ESP32-S3 + SX1262) ----
#define RADIO_SX1262
#define PIN_LORA_SCK   9
#define PIN_LORA_MISO  11
#define PIN_LORA_MOSI  10
#define PIN_LORA_CS    8
#define PIN_LORA_RST   12
#define PIN_LORA_BUSY  13
#define PIN_LORA_DIO1  14
#define LORA_TCXO_V    1.8f
#define PIN_LED        35
// GPS TX -> GPIO1, GPS PPS -> GPIO7. GPS RX not wired (the GPS needs no commands).
// GPIO1 also feeds the battery divider, a light load the GPS TX drives easily.
// GPIO47/48 also work. The `pinscan` command shows which GPIO a wire is on.
// These are defaults: `set gps <rx> <tx> <pps>` changes them at run time (reboot to apply).
#define PIN_GPS_RX     1
#define PIN_GPS_TX     -1
#define PIN_GPS_PPS    7
#define PIN_SLOT_DEBUG 19           // high at slot start, low once retuned (scope test)
#define PIN_OLED_SDA   17
#define PIN_OLED_SCL   18
#define PIN_OLED_RST   21
#define PIN_VEXT       36           // LOW powers the OLED
// External pins follow Heltec's V3 guide: GPIO 1, 2, 4, 5, 6, 7, 19, 20, 47, 48.
// GPIO26 and 33-38 are flash/SubSPI, 43/44 are USB serial, 46 is a strapping pin.
// Audio: INMP441 mic VDD 3V3, GND, L/R -> GND (left channel).
#define HAS_AUDIO      1
#define PIN_MIC_SCK    4            // INMP441 SCK (I2S bit clock)
#define PIN_MIC_WS     5            // INMP441 WS (word select)
#define PIN_MIC_SD     2            // INMP441 SD (data out of the mic)
// Audio out: MAX98357A I2S amp sharing the mic's clocks (BCLK = GPIO4, LRC = GPIO5,
// DIN = PIN_AUDIO_OUT). Set AUDIO_OUT_I2S to 0 for sigma-delta on PIN_AUDIO_OUT into an RC filter.
#define AUDIO_OUT_I2S  1
#define PIN_AUDIO_OUT  6            // MAX98357A DIN (or sigma-delta out with AUDIO_OUT_I2S 0)
#define PIN_PTT        20           // push-to-talk switch to GND (internal pull-up)
#elif defined(BOARD_HELTEC_V2)
// ---- Heltec WiFi LoRa 32 V2 (ESP32 + SX1276) ----
#define PIN_LORA_SCK   5
#define PIN_LORA_MISO  19
#define PIN_LORA_MOSI  27
#define PIN_LORA_CS    18
#define PIN_LORA_RST   14
#define PIN_LORA_DIO0  26
#define PIN_LORA_DIO1  35
#define PIN_LED        25
// GPS TX -> GPIO23, ESP32 GPIO17 -> GPS RX, GPS PPS -> GPIO39.
// GPIO 4/15/16 are the OLED and 34/35 are LoRa DIO lines, so they are avoided.
#define PIN_GPS_RX     23
#define PIN_GPS_TX     17
#define PIN_GPS_PPS    39
#define PIN_SLOT_DEBUG 13
#define PIN_OLED_SDA   4
#define PIN_OLED_SCL   15
#define PIN_OLED_RST   16
#define PIN_VEXT       21           // LOW powers the OLED
#elif defined(BOARD_TBEAM)
// ---- LilyGO T-Beam v1.0 / v1.1 / v1.2 (ESP32, SX1276 or SX1262, built-in GPS) ----
// The PMU (AXP192, or AXP2101 on v1.2) powers the radio and GPS; src/pmu.cpp turns them on.
#if defined(TBEAM_SX1262)
#define RADIO_SX1262
#define PIN_LORA_BUSY  32
#define LORA_TCXO_V    1.8f
#else
#define PIN_LORA_DIO0  26
#endif
#define PIN_LORA_SCK   5
#define PIN_LORA_MISO  19
#define PIN_LORA_MOSI  27
#define PIN_LORA_CS    18
#define PIN_LORA_RST   23
#define PIN_LORA_DIO1  33
#define PIN_LED        4
// Built-in NEO-6M / NEO-M8N: GPS TX -> GPIO34, GPIO12 -> GPS RX, PPS -> GPIO37.
#define PIN_GPS_RX     34
#define PIN_GPS_TX     12
#define PIN_GPS_PPS    37
#define PIN_SLOT_DEBUG 25
#define PIN_OLED_SDA   21           // shared with the PMU
#define PIN_OLED_SCL   22
#define PIN_OLED_RST   -1
#define PIN_VEXT       -1
#elif defined(BOARD_XIAO_S3_WIO)
// ---- Seeed XIAO ESP32-S3 + Wio-SX1262 kit (862-930 MHz) ----
// The terminal is the S3's native USB. Pins are GPIO numbers (XIAO pad names in brackets).
#define RADIO_SX1262
#define PIN_LORA_SCK   7            // D8
#define PIN_LORA_MISO  8            // D9
#define PIN_LORA_MOSI  9            // D10
#define PIN_LORA_CS    41
#define PIN_LORA_RST   42
#define PIN_LORA_BUSY  40
#define PIN_LORA_DIO1  39
#define PIN_LORA_RXEN  38           // RF switch: RX enable (DIO2 drives TX)
#define LORA_DIO2_RF_SWITCH
#define LORA_TCXO_V    1.8f
#define PIN_LED        21           // user LED, on when low
#define LED_ACTIVE_LOW
// GPS on the XIAO UART pads: GPS TX -> GPIO44 (D7), GPIO43 (D6) -> GPS RX, PPS -> GPIO1 (D0).
#define PIN_GPS_RX     44
#define PIN_GPS_TX     43
#define PIN_GPS_PPS    1
#define PIN_SLOT_DEBUG 2            // D1
#define PIN_OLED_SDA   5            // D4, the expansion board's OLED (optional)
#define PIN_OLED_SCL   6            // D5
#define PIN_OLED_RST   -1
#define PIN_VEXT       -1
#elif defined(BOARD_E22_ESP32)
// ---- Ebyte E22-400M22S (SX1262, 410-493 MHz, TCXO) wired to an ESP32 DevKitC ----
// A 400 MHz module: only the 70cm amateur band (Part 97) suits its RF filter, so this
// build starts on `band 70cm` and refuses 915/33cm. Suggested wiring (change to taste):
//   E22 SCK 18, MISO 19, MOSI 23, NSS 5, NRST 27, BUSY 26, DIO1 33, RXEN 14, TXEN 13,
//   VCC 3.3 V (the module draws ~110 mA at 22 dBm), GND. Leave DIO2 unconnected.
#define RADIO_SX1262
#define PIN_LORA_SCK   18
#define PIN_LORA_MISO  19
#define PIN_LORA_MOSI  23
#define PIN_LORA_CS    5
#define PIN_LORA_RST   27
#define PIN_LORA_BUSY  26
#define PIN_LORA_DIO1  33
#define PIN_LORA_RXEN  14
#define PIN_LORA_TXEN  13
#define LORA_TCXO_V    1.8f
#define BAND_70CM_ONLY
#define PIN_LED        2            // DevKitC blue LED
// GPS TX -> GPIO16, GPIO17 -> GPS RX, PPS -> GPIO4.
#define PIN_GPS_RX     16
#define PIN_GPS_TX     17
#define PIN_GPS_PPS    4
#define PIN_SLOT_DEBUG 25
#define PIN_OLED_SDA   21           // optional SSD1306
#define PIN_OLED_SCL   22
#define PIN_OLED_RST   -1
#define PIN_VEXT       -1
#else
// ---- LilyGO T3 LoRa32 V2.1_1.6 (ESP32 + SX1276) ----
#define PIN_LORA_SCK   5
#define PIN_LORA_MISO  19
#define PIN_LORA_MOSI  27
#define PIN_LORA_CS    18
#define PIN_LORA_RST   23
#define PIN_LORA_DIO0  26
#define PIN_LORA_DIO1  33
#define PIN_LED        25
// GPS TX -> ESP32 GPIO34 (input only), ESP32 GPIO4 -> GPS RX, GPS PPS -> GPIO39.
// GPIO 2/13/14/15 are used by the SD card slot on V2.1, so they are avoided.
#define PIN_GPS_RX     34
#define PIN_GPS_TX     4
#define PIN_GPS_PPS    39
#define PIN_SLOT_DEBUG 12
#define PIN_OLED_SDA   21
#define PIN_OLED_SCL   22
#define PIN_OLED_RST   -1
#define PIN_VEXT       -1
#endif
#ifndef HAS_AUDIO
#define HAS_AUDIO      0
#endif
#ifdef LED_ACTIVE_LOW
#define LED_ON  LOW
#define LED_OFF HIGH
#else
#define LED_ON  HIGH
#define LED_OFF LOW
#endif
#ifndef AUDIO_OUT_I2S
#define AUDIO_OUT_I2S  0
#endif
#define GPS_BAUD       9600

// ---- Radio parameters (design doc defaults) ----
#define LORA_BW_KHZ        125.0f
#define LORA_SF            7
#define LORA_CR            5        // 4/5
#define LORA_SYNC_WORD     0x12     // private network sync word
#define LORA_PREAMBLE      6
#define LORA_POWER_DEFAULT 2        // dBm; keep low on a bench
#ifdef RADIO_SX1262
#define LORA_POWER_MIN     -9       // SX1262 range -9..+22 dBm
#define LORA_POWER_MAX     22
#else
#define LORA_POWER_MIN     2        // SX1276/78 PA_BOOST pin (all supported boards): 2..17 dBm
#define LORA_POWER_MAX     17
#endif

// Channel plan: 127 channels, 902.3 + 0.2*k MHz (k = 0..126)
#define CH_COUNT       127
#define CH_BASE_MHZ    902.3f
#define CH_STEP_MHZ    0.2f
#define CH_DEFAULT     63           // 914.9 MHz: fixed channel with hop off, bench sync channel
// 70 cm (Part 97): logical channel k -> 433.1 + 0.2*(k mod 10) MHz, 433.1-434.9 MHz.
// Stays inside 433-435 MHz, clear of the 432-433 weak-signal and 435-438 satellite segments.
#define CH70_BASE_MHZ  433.1f
#define CH70_COUNT     10

// ---- TDMA timing (design doc defaults) ----
#define SLOT_US        120000       // T: slot time; fits a 57-byte packet (Codec2 2400 voice)
#define GUARD_US       5000         // G: guard time; TX starts G/2 into the slot
// Slots in the 20 s dwell window of Part 15.247 (167 at T = 120 ms).
#define DWELL_WINDOW_SLOTS ((20000000 + SLOT_US - 1) / SLOT_US)
// Bench time mode only: every SYNC_PERIOD slots (on the hop channel), and in the slot
// of each epoch that hops to the fixed channel, the bench master sends its time beacon.
#define SYNC_PERIOD    32

// ---- Packet sizes ----
#define PKT_HEADER_LEN 6
#define PKT_TEXT_MAX   42           // text per packet stays 42 characters (48-byte packets)
#define MSG_TEXT_MAX   200          // long texts go as up to 5 fragments (msg.h)
// Largest payload (voice, beacon). A 57-byte packet is 105.7 ms on air at SF7/125 kHz
// (58 bytes would be 110.8): it fits a 120 ms slot with G = 5 ms and a few ms of TX
// latency, and 3 hits on one channel in 20 s stay under 400 ms.
#define PKT_PAYLOAD_MAX 51
#define PKT_MAX_LEN    (PKT_HEADER_LEN + PKT_PAYLOAD_MAX)   // 57 bytes

#define FW_VERSION     "0.30.10"
