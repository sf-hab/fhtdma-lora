# Wiring

[Back to the README](../README.md)

Everything you wire yourself, board by board: GPS (with PPS), audio and PTT
(Heltec V3), the E22 module on a DevKitC, and the Pi bridge. The radio and OLED are
built into most boards; their pins are listed for reference only.

**Rules for every board**

- Pin numbers are **GPIO numbers**, not header positions. Board silkscreens and pin
  cards don't always print GPIO numbers (see the Heltec V3 section).
- ESP32 pins are **3.3 V only**. Never put 5 V on a GPIO. Power 3.3 V parts from 3V3.
- Connect GND between the board and every module.
- Pins are defaults. The GPS pins can be changed at run time (`set gps <rx> [tx] [pps]`,
  then `reboot`); pins the radio, OLED, USB, LED or audio use are refused. Other pins are
  set in `include/config.h` and need a rebuild.
- Never transmit without an antenna for the band (915/33 cm or 70 cm).

## At a glance: what to wire on each board

| Board (env) | GPS TX → ESP32 | ESP32 → GPS RX | GPS PPS | Other things to wire |
|---|---|---|---|---|
| Heltec V3 / V3.2 (`heltec_v3`) | GPIO1 | not wired | GPIO7 | INMP441 mic, MAX98357A amp, PTT (below) |
| Heltec V2 (`heltec_v2`) | GPIO23 | GPIO17 | GPIO39 | none |
| LilyGO T3 LoRa32 V2.1_1.6 (`lora32_v21`) | GPIO34 | GPIO4 | GPIO39 | none |
| LilyGO T-Beam, all variants (`tbeam`, `tbeam_sx1262`, `tbeam_433`, `tbeam_sx1262_433`) | built in (34) | built in (12) | built in (37) | none: GPS, radio and OLED are on the board |
| Seeed XIAO ESP32-S3 + Wio-SX1262 (`xiao_s3_wio`) | GPIO44 (D7) | GPIO43 (D6) | GPIO1 (D0) | none: the radio is on the kit |
| Ebyte E22-400M22S + ESP32 DevKitC (`e22_400m_esp32`) | GPIO16 | GPIO17 | GPIO4 | the whole E22 module (below) |

"ESP32 → GPS RX" is only needed for GPS power save (`set powersave on`); time and
position work without it. PPS is needed for `set time gps`.

## The GPS module (u-blox NEO-6M or similar)

| GPS pin | Wire to |
|---|---|
| VCC | 3V3 of the board (GY-GPS6MV2 style breakouts also take 5 V on VCC; their TX is still 3.3 V) |
| GND | GND |
| TX | the board's "GPS TX → ESP32" pin |
| RX | the board's "ESP32 → GPS RX" pin, or leave open |
| PPS | the board's PPS pin. Many breakouts have no PPS pad: it is the pin that drives the blinking fix LED; solder a wire to the LED's resistor on the module side |

`gps` on the terminal shows whether NMEA is arriving, the fix, satellites and PPS
pulses. No NMEA at all usually means TX and RX are swapped. The PPS only pulses once
the GPS has a fix (the LED blinks once a second then).

## Heltec WiFi LoRa 32 V3 / V3.2

Radio (SX1262) and OLED are built in. Heltec's pin map shows where each GPIO is on the
headers: https://resource.heltec.cn/download/WiFi_LoRa_32_V3/Wi-Fi_LoRa32_V3.2_Pinmap.png

| GPIO | Used for | Wire to | On a printed Heltec **V2** pin card it is labelled |
|---|---|---|---|
| 1 | GPS in (ESP32 RX) | GPS TX | "33" (the first 33, between 26 and 32) |
| 7 | GPS PPS | GPS PPS | "21" |
| 4 | I2S bit clock | INMP441 SCK and MAX98357A BCLK | "14" |
| 5 | I2S word select | INMP441 WS and MAX98357A LRC | "12" |
| 2 | mic data | INMP441 SD | "26" |
| 6 | audio out | MAX98357A DIN | "13" |
| 20 | PTT | push button to GND | "17" |
| 19 | slot timing pulse (optional) | scope probe | "16" |
| 47, 48 | free | e.g. `set gps 1 48 7` to wire GPS RX for power save | "5", "15" |

The V2 card column is for people holding the V2 card next to a V3 board (the header
positions match; the printed numbers are V2 GPIOs). Check against the V3.2 pin map above.

Don't wire anything to GPIO43/44 (USB serial, the header pins labelled U0TXD/U0RXD),
GPIO26 or 33-38 (flash), GPIO0, 3, 45 or 46 (boot strapping), or RST.
Built in: LoRa SCK 9, MISO 11, MOSI 10, CS 8, RST 12, BUSY 13, DIO1 14; OLED SDA 17,
SCL 18, RST 21, Vext 36 (low powers the OLED); LED 35.

### Audio and PTT (Heltec V3 only)

The mic and the MAX98357A amp share one I2S bus: same bit clock and word select,
separate data lines.

| Part | Pin | Heltec V3 |
|---|---|---|
| INMP441 VDD / GND | power | 3V3 / GND |
| INMP441 SCK | I2S bit clock | GPIO4 |
| INMP441 WS | I2S word select | GPIO5 |
| INMP441 SD | data from mic | GPIO2 |
| INMP441 L/R | channel select | GND (left channel) |
| MAX98357A VIN / GND | power | 5V (louder) or 3V3 / GND |
| MAX98357A BCLK | I2S bit clock | GPIO4 (shared with mic SCK) |
| MAX98357A LRC | I2S word select | GPIO5 (shared with mic WS) |
| MAX98357A DIN | data to amp | GPIO6 |
| MAX98357A SD, GAIN | leave unconnected | (on, 9 dB gain) |
| Speaker | 4-8 ohm | amp + and - only, neither to GND |
| PTT switch | to GND when pressed | GPIO20 (internal pull-up, 20 ms debounce) |

Keep the mic leads under about 10 cm. Never wire PTT to 5 V.

I2S runs as master at 8 kHz with 32-bit slots, both directions on one port. The mic
sample is shifted right 14 bits to 16-bit PCM with the DC removed. Each output sample
goes in both slots, so the amp plays it whatever its SD pin selects. Amp gain: GAIN
unconnected = 9 dB, to GND = 12 dB, 100k to GND = 15 dB, to VIN = 6 dB, 100k to VIN = 3 dB.
`audio gain <dB>` sets the output level for the tone and loopback, -40 to +30 dB,
default -12, saved in flash.

Without an amp board, set `AUDIO_OUT_I2S 0` in `include/config.h`: GPIO6 then puts out
8-bit sigma-delta at 312 kHz for a 1k/10nF RC low-pass into a small powered speaker.

Bench checks:

1. `audio meter on`, then talk: the level should rise from about -70 dBFS to -30 or
   higher. If it stays near -120 or never moves, try `audio mic right`.
2. `audio tone on`: a 1 kHz tone on the output. `audio tone off` to stop.
3. `audio loop ptt`: hold PTT and talk to hear yourself (keep the speaker away from
   the mic). `[PTT down]` / `[PTT up]` print on the terminal and PTT shows on the OLED.

## Heltec WiFi LoRa 32 V2

Radio (SX1276) and OLED are built in.

| GPIO | Used for | Wire to |
|---|---|---|
| 23 | GPS in (ESP32 RX) | GPS TX |
| 17 | GPS out (ESP32 TX) | GPS RX (optional) |
| 39 | GPS PPS (input only pin) | GPS PPS |
| 13 | slot timing pulse (optional) | scope probe |

Built in: LoRa SCK 5, MISO 19, MOSI 27, CS 18, RST 14, DIO0 26, DIO1 35; OLED SDA 4,
SCL 15, RST 16, Vext 21; LED 25. No audio on this board.

## LilyGO T3 LoRa32 V2.1_1.6

Radio (SX1276) and OLED are built in.

| GPIO | Used for | Wire to |
|---|---|---|
| 34 | GPS in (ESP32 RX, input only pin) | GPS TX |
| 4 | GPS out (ESP32 TX) | GPS RX (optional) |
| 39 | GPS PPS (input only pin) | GPS PPS |
| 12 | slot timing pulse (optional) | scope probe |

Built in: LoRa SCK 5, MISO 19, MOSI 27, CS 18, RST 23, DIO0 26, DIO1 33; OLED SDA 21,
SCL 22; LED 25. No audio on this board.

## LilyGO T-Beam (v1.0 / v1.1 / v1.2, 915 and 433 MHz)

Nothing to wire: GPS, radio, OLED and the power chip are on the board. Fit the LoRa
antenna (915 or 433 MHz to match the board) and the GPS antenna before powering it.

| Function | GPIO |
|---|---|
| GPS TX → ESP32 / ESP32 → GPS RX / PPS | 34 / 12 / 37 |
| LoRa SCK / MISO / MOSI / CS / RST | 5 / 19 / 27 / 18 / 23 |
| LoRa DIO0 / DIO1 (SX1276 or SX1278: `tbeam`, `tbeam_433`) | 26 / 33 |
| LoRa DIO1 / BUSY (SX1262, TCXO 1.8 V: `tbeam_sx1262`, `tbeam_sx1262_433`) | 33 / 32 |
| OLED + power chip (AXP192 or AXP2101) I2C SDA / SCL | 21 / 22 |
| LED | 4 |
| Slot timing pulse (optional, header pin) | 25 |

At boot it prints `boot: pmu AXP192` (or AXP2101): the power chip switches the radio and
GPS on. "PMU not found" means they may be unpowered. The radio module's shield or label
says SX1276/SX1278 or SX1262, which picks the env.

## Seeed XIAO ESP32-S3 + Wio-SX1262

The radio board plugs onto the XIAO; only the GPS is wired. Pad names in brackets.

| GPIO | Used for | Wire to |
|---|---|---|
| 44 (D7) | GPS in (ESP32 RX) | GPS TX |
| 43 (D6) | GPS out (ESP32 TX) | GPS RX (optional) |
| 1 (D0) | GPS PPS | GPS PPS |
| 2 (D1) | slot timing pulse (optional) | scope probe |
| 5 (D4) / 6 (D5) | OLED SDA / SCL | the expansion board's SSD1306, if fitted |

The terminal is the XIAO's own USB-C port (GPIO19/20). Built in (kit): LoRa SCK 7 (D8),
MISO 8 (D9), MOSI 9 (D10), NSS 41, RST 42, BUSY 40, DIO1 39, RX enable 38, DIO2 drives
the TX switch, TCXO 1.8 V; LED 21 (on when low). The Wio-SX1262 covers 862-930 MHz only.

## Ebyte E22-400M22S on an ESP32 DevKitC (70 cm only)

The module is wired by hand. Keep the SPI wires short (under about 10 cm).

| E22-400M22S pin | ESP32 DevKitC GPIO |
|---|---|
| VCC | 3.3 V (the module draws about 110 mA at 22 dBm: use the DevKitC's 3V3, not a weak regulator) |
| GND (all of them) | GND |
| SCK | 18 |
| MISO | 19 |
| MOSI | 23 |
| NSS | 5 |
| NRST | 27 |
| BUSY | 26 |
| DIO1 | 33 |
| RXEN | 14 |
| TXEN | 13 |
| DIO2 | not connected |
| ANT | 70 cm antenna (SMA pigtail or u.FL); never transmit without it |

| Also on the DevKitC | GPIO |
|---|---|
| GPS TX → ESP32 / ESP32 → GPS RX / PPS | 16 / 17 / 4 |
| Optional SSD1306 OLED SDA / SCL (3V3, GND) | 21 / 22 |
| Slot timing pulse (optional) | 25 |
| LED (on the DevKitC) | 2 |

The firmware tries the module's TCXO at 1.8 V and falls back to a crystal. The ESP32
drives RXEN/TXEN itself, so DIO2 stays open.

## The Pi bridge

A node at a Pi needs only its USB cable to the Pi (power and serial in one). Use a
short, good cable; for a remote site, a powered hub if the Pi also feeds other loads.
Set it up as in [fhtdma-pi](https://github.com/dcmk1mr2/fhtdma-pi).

## Slot timing pulse

Every board puts out a short pulse at the start of each slot on its "slot timing pulse"
pin. Two boards' pulses on a two-channel scope show how well their clocks agree (the
time beacon sync is normally within a few hundred microseconds). It's optional; leave it
unconnected otherwise.
