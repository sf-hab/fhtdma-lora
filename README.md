# FH-TDMA LoRa node firmware

Firmware for a frequency-hopped TDMA LoRa network: US 902-928 MHz under FCC Part 15.247,
or the 33 cm and 70 cm amateur bands under Part 97. Time comes from GPS (PPS) where a
node has it, and otherwise from a node the net chooses as its time source. Current
version: **0.30.12**.

| Board | Radio | PlatformIO env |
|-------|-------|----------------|
| Heltec WiFi LoRa 32 V3 / V3.2 (ESP32-S3) | SX1262 | `heltec_v3` (default; only board with audio/voice) |
| LilyGO T3 LoRa32 V2.1_1.6 | SX1276 | `lora32_v21` |
| LilyGO T-Beam v1.0/1.1/1.2 (built-in GPS) | SX1276 or SX1262 | `tbeam`, `tbeam_sx1262` (433 MHz: `tbeam_433`, `tbeam_sx1262_433`) |
| Seeed XIAO ESP32-S3 + Wio-SX1262 | SX1262 | `xiao_s3_wio` |
| Ebyte E22-400M22S on an ESP32 DevKitC | SX1262, 410-493 MHz | `e22_400m_esp32` (70 cm Part 97 only) |
| Heltec WiFi LoRa 32 V2 | SX1276 | `heltec_v2` |

All boards use the same packet format and settings, so they can share a net (on the same
band). Hardware testing so far is on Heltec V3.2 boards (up to 6 nodes): static and managed
slots, time without GPS, CW/RTTY station ID and voice (Codec2 2400 bit/s is good with good audio hardware and the
levels set right; see Getting good voice in docs/using-the-net.md). The other boards' builds are compile-checked only.
Design doc: https://claude.ai/artifact/E8x5DL42hH3cXBXfDEWVhU

**In this file:** Quick start · Wiring at a glance · How it works · Build and flash · Code layout

**More in [docs/](docs/):**

| Page | What's there |
|------|--------------|
| [Wiring](docs/wiring.md) | Every board: GPS and PPS, Heltec V3 audio and PTT (with the V2 pin-card labels), E22 module, slot pulse |
| [Using the net](docs/using-the-net.md) | Voice, position reports, texts, busy channels and blocks, fixed-frequency nets, adaptive power, spreading factor and bandwidth, power save |
| [Other boards](docs/boards.md) | LilyGO T-Beam, Seeed XIAO ESP32-S3, Ebyte E22-400M22S |
| [Amateur bands (Part 97)](docs/part97.md) | 33 cm and 70 cm, station ID, orthogonal nets, capacity |
| [Noise survey](docs/noise-survey.md) | Wardriving: map where the band is noisy, real signals or receiver overload |
| [Terminal commands](docs/commands.md) | Every command, grouped |
| [Time, GPS and a bench test](docs/time-and-gps.md) | How nodes agree on time with or without GPS, a bench test, GPS noise that prevents a fix |
| [Phone terminal](docs/phone.md) | Run a node from Chrome on an Android phone over USB: buttons, node list, texts, saved log |
| [Pi bridge](https://github.com/dcmk1mr2/fhtdma-pi) (separate repo) | Raspberry Pi at a high site joining nets: `@CALL` and `@ALL` across nets, Pi-to-Pi over Ethernet |

## Quick start

1. **Flash** every board with its env (`.\upload_all.bat`, or `-Env tbeam` etc. for other
   boards; see Build and flash).
2. **Per node**, one board at a time (PuTTY or `pio device monitor`):
   `set mycall <CALL>`, a call sign unique on the net. On the amateur bands nothing
   transmits without it.
3. **Same on every node**, easiest with `send_all.bat` or a settings file
   (`send_all.bat -File net.txt`):
   - `set call <NETCALL>`: the net call seeds the hop sequence.
   - `set band 915|33cm|70cm`, then `reboot`.
   - Time: keep the default `set time auto`. Nodes with a GPS fix use it, the rest follow
     a time source the net picks by itself.
   - `set power <dBm>`, the maximum. Adaptive power keeps it lower when it can.
   - Only if you use them: `set sf`, `set group` / `set netmode static`, `set block ...`.
4. **Check:** after about 30 s `status` shows "synced" and a net role, and `who` lists the
   net. Then `text` sends messages, `pos` shows positions, `scan` shows busy channels.
5. **Optional per node:** `set pos <lat> <lon>` (no GPS), `set powersave on` (trackers),
   `set voice off` (no audio hardware).

An example `net.txt` for `send_all.bat -File` (one command per line, `#` starts a comment):

```
# net settings for the bench
set call W6MRR
set band 33cm
set time auto
set power 2
903.0-903.6      # a bare frequency or range is sent as "set block ..."
```

## Wiring at a glance

GPIO numbers, 3.3 V logic only, GND common to everything. Details, built-in pins and
pins to avoid for each board: [docs/wiring.md](docs/wiring.md).

| Board | GPS TX → ESP32 | ESP32 → GPS RX | GPS PPS | Also wire |
|---|---|---|---|---|
| Heltec V3 / V3.2 | GPIO1 | (none) | GPIO7 | mic, amp, PTT: see below |
| Heltec V2 | GPIO23 | GPIO17 | GPIO39 | |
| LilyGO T3 LoRa32 V2.1 | GPIO34 | GPIO4 | GPIO39 | |
| LilyGO T-Beam (all) | built in | built in | built in | nothing |
| XIAO ESP32-S3 + Wio-SX1262 | GPIO44 (D7) | GPIO43 (D6) | GPIO1 (D0) | |
| E22-400M22S + DevKitC | GPIO16 | GPIO17 | GPIO4 | E22: SCK 18, MISO 19, MOSI 23, NSS 5, NRST 27, BUSY 26, DIO1 33, RXEN 14, TXEN 13, 3.3 V |

GPS power: 3V3 and GND. "ESP32 → GPS RX" is optional (GPS power save only). Change the
GPS pins with `set gps <rx> [tx] [pps]` and `reboot`.

Heltec V3 audio (one I2S bus) and PTT. In brackets: the label at that spot on a printed
Heltec V2 pin card.

| Heltec V3 | Wire to |
|---|---|
| GPIO4 ("14") | INMP441 SCK and MAX98357A BCLK |
| GPIO5 ("12") | INMP441 WS and MAX98357A LRC |
| GPIO2 ("26") | INMP441 SD (INMP441 L/R to GND, VDD to 3V3) |
| GPIO6 ("13") | MAX98357A DIN (VIN 5V or 3V3; speaker on + and - only) |
| GPIO20 ("17") | PTT button to GND |
| GPIO1 ("33", the first one) / GPIO7 ("21") | GPS TX / GPS PPS |

A node at a Raspberry Pi bridge needs only its USB cable ([fhtdma-pi](https://github.com/dcmk1mr2/fhtdma-pi)).

## How it works

- **TDMA:** slot T = 120 ms, guard G = 5 ms (TX starts 2.5 ms into the slot), N slots per
  frame (default 8, up to 256). Text packets are 48 bytes (95.5 ms at SF7/125 kHz, 42
  characters each; longer texts up to 200 characters go as several); voice packets and
  beacons are up to 57 bytes (105.7 ms).
- **Hopping:** every slot on a new channel, in an order seeded by the net call sign
  (`set call`, same on every node). 127 channels on 902.3-927.5 MHz; on 70 cm, 10
  channels on 433.1-434.9 MHz (movable, `set base70`). Worst-case dwell is 317 ms per 20 s on one channel (Part
  15 limit 400 ms).
- **Call signs:** each node has its own call sign (`set mycall`, up to 8 characters),
  shown on every received line, message and the OLED. Packets carry a 1-byte node ID.
- **Slots:** in managed mode (default) a net manager hands out slots; in static mode a
  node's slot is its `set id`.
- **Time:** `set time auto` (default): a node's own GPS (PPS) when it has a fix, else the
  time beacons of the best source heard (GPS before free-running, then the lower ID), else
  the node becomes the source itself. Time sources hand over by themselves.
- **Voice (Heltec V3):** Codec2 push-to-talk at 2400 (default), 1600 or 1200 bit/s.
  The talker gets every slot while PTT is held.
- **Bands:** `set band 915` (Part 15, default), `33cm` or `70cm` (Part 97: needs
  `set mycall`; identifies by CW and RTTY on a fixed frequency).
- **Position reports:** each node sends its GPS position (or a fixed one) in its own slot,
  more often when it moves or climbs; `pos` lists everyone's position, distance and bearing.
- **Texts:** acknowledged by the nodes that hear them and resent if nobody does; `@` and a
  call sign (e.g. `@KD2ABC meet at 5`) addresses one node; up to 200 characters.
- **Channels:** every node measures idle channels (`scan`) and holds a packet if its slot's
  channel is busy. The manager leaves busy and hand-blocked channels (`set block`) out of
  the hop set for the whole net.
- **Power:** adaptive TX power (just enough for the farthest node), an optional faster
  spreading factor for close nets (`set sf`), and `set powersave` for trackers.

### How a net forms (managed mode)

1. A node that's synced and hopping **listens** for a manager beacon (`set listen`, default 20 s).
2. If it hears none, it waits a random 1-5 frames and **starts the net as manager**
   with N = `set n` (default 8). Its beacon goes in frame position 0 of every frame.
3. Other nodes hear the beacon and **join**: they send a JOIN with their ID and call sign in
   a random free slot. The manager gives each a short address and one slot, and
   acknowledges in its beacon. The slot map rides in the beacon, 4 entries at a time.
4. When there are no free slots, the manager **doubles N**, announced 3 frames ahead.
5. Idle members send a small keepalive every 10 frames. A node silent for 30 frames
   loses its slot.
6. The manager names the 3 longest-joined nodes as **deputies**. If beacons stop,
   deputy 1 takes over after 3 frames (deputy 2 after 6, deputy 3 after 9) with the
   same slot map, so nobody has to rejoin.
7. If two managers hear each other, the one with the **lower ID** keeps the role and
   the other rejoins. So that they do hear each other, a manager skips about 1 beacon
   in 8 to listen and repeats its beacon in its own slot every 2nd frame. A deputy that
   took over only because it lost the manager for a moment hands the net back and stays
   a member.
8. **Call signs:** `set mycall` (up to 8 characters, default N-XXXX; `set name` still
   works). The manager refuses a duplicate and sends the directory in free slots. Messages show the sender's call sign,
   and `who` lists the net.

`set netmode static` gives fixed slots instead (slot = `set id`, no manager).

## Build and flash

Install PlatformIO (VS Code extension or `pip install platformio`), then:

```
pio run -e heltec_v3 -t upload    # build and flash (pick your board's env)
pio device monitor                # open the terminal at 115200 baud
```

**Flash every board at once (Windows):** plug all boards in, close any serial
monitors, and double-click `upload_all.bat` (or run `.\upload_all.ps1`). It builds
once, finds every CP210x/CH9102 board and uploads to each. If PowerShell blocks
`.ps1` scripts, use `.\upload_all.bat` with the same options. Use `-Ports COM3,COM5` to pick
ports, or `-Env tbeam` (etc.) for another board type. Mixed boards: one run per type,
with `-Ports`.

**Open a terminal on every board (Windows):** double-click `putty_all.bat`. It opens a
PuTTY window at 115200 8N1 for each COM port it finds. Edit the `PUTTY` line if putty.exe
isn't in `C:\Program Files\PuTTY`.

**Send commands to every board (Windows):** `.\send_all.bat <command>` from PowerShell or
a Command Prompt in this folder, e.g. `.\send_all.bat set netmode managed` or
`.\send_all.bat status`. It finds the boards like `upload_all` does, types the command into
each one's terminal and prints each reply. `-Ports COM3,COM5` picks the ports yourself.
Close PuTTY first (an open port shows as busy). Settings save on each board as usual;
per-board settings such as `set mycall` still need one board at a time.

**Log every board (Windows):** `.\log_all.bat` records every board's terminal, with
timestamps, to `logs\<date_time>\` (one `COMx.log` per board plus `all.log` with all boards
in time order) and asks each board for `who` and `status` every 5 minutes
(`-EveryMin 2` to change it, `0` never). Lines starting with `*` or `!` also show on screen.
Close PuTTY first. Ctrl+C stops it; send the folder when reporting a bench problem.

**Commands from a text file:** `.\send_all.bat -File net.txt` sends every line of the file
to every board, in order (one serial session per board). Blank lines and anything after `#`
are skipped. A line that is only a frequency or a range (`927.5`, `903.0-903.6`) is sent as
`set block <line>`, so a plain list of known transmitters works as a blocklist file. With one
board, pasting the same lines into its PuTTY window works too.

If an upload stalls at "Connecting...", hold the PRG/BOOT button until it starts.
On Windows the boards need the CP210x USB driver.

## Code layout

```
docs/              user documentation (wiring, using the net, boards, Part 97, commands, ...)
web/phone.html     phone terminal page (WebUSB / Web Serial), see docs/phone.md
pi/README.md       pointer: the Pi bridge software is in github.com/dcmk1mr2/fhtdma-pi
include/config.h   pins, radio parameters, channel plan
src/main.cpp       setup and main loop
src/settings.*     config saved in flash (NVS), net tag
src/timebase.*     network time: clock discipline from GPS PPS or time beacons
src/timesrc.*      time mode auto: which node is the time source
src/gps.*          NMEA parsing, PPS interrupt, gps command
src/radio.*        radio task: TDMA slot scheduler, retune, TX queue, RX timestamps
src/hopseq.*       call-sign hop sequence (SHA-256 key, SipHash, Fisher-Yates)
src/packet.*       packet header encode/decode
src/app.*          text, test mode, beacons, per-node stats
src/terminal.*     serial terminal
src/display.*      OLED status screen
src/audio.*        INMP441 I2S mic, MAX98357A I2S out (or sigma-delta), PTT, audio tests
src/voice.*        Codec2 push-to-talk: encode, floor control, jitter buffer, decode
src/net.*          net manager: listen, join, slot map, N growth, call signs, failover
src/pmu.*          T-Beam power chip (AXP192/AXP2101): powers the radio and GPS
src/pos.*          position reports: when to send, encode/decode, pos command, distances
src/apc.*          adaptive TX power: path loss per node, power for the farthest one
src/msg.*          text acknowledgements, retries, duplicate filter, @CALL addressing, long texts
src/bridge.*       bridge mode: $FHB lines to a Pi over USB serial (bridgeframe.h: checksum)
test/host/         host test for the hop sequence:
                   g++ -std=c++17 -I. -I../../src test_hopseq.cpp ../../src/hopseq.cpp -lcrypto
test/host/test_msg.cpp  text ACK/retry logic (build line at the top of the file)
test/host/test_apc.cpp  adaptive power logic
test/host/test_bridgeframe.cpp  $FHB frame checksum and parsing (same vector as fhtdma-pi tests/test_bridge.py)
test/host/test_timesrc.cpp  time mode auto: source choice, takeover, GPS handover
test/host/test_timebase.cpp clock discipline (PPS, holdover, glitches)
test/host/check_boards.sh   compile check of every board against header stubs (no PlatformIO needed)
test/host/sim/     12-node simulation of the net manager (join, growth, duplicate
                   names, failover, two nets merging, long-text slot grants); see sim_main.cpp for the build
```

## Contact

- Martin, W6MRR: W6MRR@ARRL.net
- SF-HAB: https://SF-HAB.org
