# Version history

[Back to the README](../README.md)

**Pi bridge moved** to its own repository, https://github.com/dcmk1mr2/fhtdma-pi (with an
installer and Pi 4/5 notes); `pi/README.md` points there.

**Pi bridge 1.1** (no firmware change): `#NETB text` or `#NETB,NETC text` sends a text to
the named nets through the Pi bridges, with a "heard by" report per net. `@` stays for call
signs, `#` is for net calls.

**0.25.0:** Pi bridge, high node steps 1 to 3 ([pi/README.md](../pi/README.md)).
- `set bridge on`: the node talks checksummed `$FHB` lines to a Pi over USB serial (texts
  and positions heard, its net's directory; sends texts for the Pi and reports their
  acknowledgements). It acknowledges `@CALL` texts for calls the Pi says are on other nets.
- `pi/fhbridge.py`: bridge program for a Raspberry Pi. Logs, keeps the call-sign directory,
  routes `@CALL` and `@ALL` between nets on one Pi and between Pis over UDP (peers listed
  by hand, message IDs and hop counts against duplicates and loops), delivery reports.
  `pi/test_bridge.py` tests it with simulated nodes.
- Docs: wiring for every board in docs/wiring.md and a summary in the README, with the
  Heltec V2 pin-card labels for the V3 pins.
Untested on hardware.

**0.24.0:** from a design review (Gemini).
- Voice: at PTT the codec steps down from `set codec` to the first rate that keeps up with
  this net's share of slots (small N, beacon and bench sync slots), with a warning. The
  setting is kept.
- Voice: ACK/telemetry window. A talker leaves 1 slot in 32 to its owner when the codec
  still keeps up, so texts, ACKs and positions get through during long PTT holds. Text
  retries wait while voice is on the air.
- `set base70 <MHz>`: 70cm channel plan base at run time (was a build constant).
- `set bw 125|62.5`: 62.5 kHz bandwidth, SF5 only (SX1262), about 3 dB more sensitivity.
- Power save: GPS put in its power save mode (UBX-CFG-RXM) when powersave is on and time
  mode isn't gps; opt-in `set lightsleep on` sleeps the ESP32 in radio-standby slots.
- README split into docs/ (wiring, using the net, boards, Part 97, commands, bench test,
  history).
All new features are untested on hardware. Nets using `set bw 62.5` or a moved `base70`
need the same setting on every node.

**0.23.1:** `send_all.bat -File <file>` sends every line of a text file to every board (bare
frequencies become `set block`). README: quick start, contents, grouped command reference,
blocklist file example. No firmware behaviour change.

**0.23.0:** `set block <MHz>[-<MHz>]`, `set unblock`, `set block clear`: hand blocklist for known
transmitters. The manager leaves blocked channels out of the hop set before busy ones (31 in all
at most) and sends the set in the beacon; static nodes apply their own. Works on 70cm (2 of 10
frequencies) and in orthogonal mode (blocked slots stay silent). Nets using blocks need 0.23 on
every node.

**0.22.1:** README: node and net capacity (per net, orthogonal, independent, 70cm). No code change.

**0.22.0:** orthogonal nets from the terminal: `set group <CALL>|off` and `set netnum 0-9`.
Nets of one group hop from the group call, 12 channels apart, and never share a channel
(915 and 33cm; ignored on 70cm). Adaptive hop set is off in this mode. Default is off
(independent hopping), so 0.22 works with 0.21; all nodes of an orthogonal net need 0.22.

**0.21.3:** README: Part 97 notes for independent and orthogonal nets (spread spectrum
conditions, power, ID, encryption, band cautions). No firmware behaviour change.

**0.21.2:** `set power` accepts the SX1262's full range, -9 to +22 dBm (was 2 to 22), and
adaptive power can go that low too. SX1276/78 boards stay at 2 to 17 dBm (PA_BOOST output).

**0.21.1:** build envs `tbeam_433` and `tbeam_sx1262_433` for 433 MHz T-Beams (band locked
to 70cm, like `e22_400m_esp32`). No firmware behaviour change.

**0.21.0:** `set powersave on` for balloon and tracker nodes. The radio stands by in slots
that don't matter (it keeps beacons, sync, one full frame in 8, and the ACK window after a
text), the CPU runs at 80 MHz when voice is off, and the OLED is off. `status` shows the
share of slots slept. Works with 0.20 nodes.

**0.20.0:** `set sf 7|6|5`, a net-wide speed option for nets with strong links (SX1262 boards).
Shorter airtime in the same slot plan. `status` shows the margin each SF would have to the
farthest node. Default stays SF7, so 0.20 nodes work with 0.19; a net on SF6/SF5 needs every
node set the same.

**0.19.0:** adaptive hop set. The net manager skips channels its survey finds busy (up to 31,
with the count chosen so the rest split into 3 equal lanes) and sends the set in every
beacon (version, start slot, 16-byte mask). Skipped slots move to allowed channels without
breaking the 400 ms / 20 s dwell limit or equal use (see "Adaptive hop set"). `set hopadapt`,
`set hopbusy`. All nodes in a net should run 0.19 once a hop set is active.

**0.18.0:** adaptive TX power. Nodes report their TX power (ALIVE byte 8, POS byte 37, TEST
bytes 16-17, a trailing ACK byte, beacon byte 41); each node sends with just enough power for
its farthest node plus `set apcmargin` (default 15 dB), never above `set power`. SF stays 7
(slower SFs don't fit the 140 ms slot). `set apc off` restores fixed power. Works with 0.17,
but older nodes don't report power and are left out of the estimate.

**0.17.0:** idle-time channel survey and listen before talk. Every node measures each hop
channel in slots where its net is quiet and notes packets from other LoRa nets; `scan` shows
busy channels. Before sending in its own slot a node checks the channel and holds the packet
for its next slot if it is above `set lbt` (default -90 dBm). Hop pattern unchanged; works
with 0.16 nodes.

**0.16.0:** long texts, up to 200 characters, sent as up to 5 fragments (TEXT header flags =
index << 4 | count) with one sequence number and acknowledged once when complete. The manager
grants the sender the free positions of the next frames (new beacon byte 40), so a long text
takes about two frames, not five; JOIN and directory packets stay out of granted positions.
Short texts are sent exactly as before. Mixed nets work, but nodes older than 0.16 don't
reassemble long texts (0.15 shows the first fragment only); reflash all nodes to use them.

**0.15.0:** text acknowledgement and retry. Receivers answer each text with an ACK
(packet type 10, up to 13 per packet) in their own slot; the sender shows who heard it and
resends an unacknowledged text up to `set retries` times (default 2) with the same sequence
number, which receivers show only once. `@CALL text` is directed: only that node
acknowledges. Talks to 0.14 and 0.13 (they ignore ACKs and may show a resent text twice);
reflash every node to get acknowledgements from all of them.

**0.14.0:** position reports (packet type 9): GPS or fixed position, sent at least every
`set posint` seconds and sooner when moving, climbing or turning; `pos` command, distance in
`who`, `set posecho line|csv|off`, `set pos <lat> <lon> [alt]` for nodes without GPS. A report
also serves as keepalive and LoRa ID. Talks to 0.13.x (older nodes ignore the reports).

**0.13.0:** Part 97 station ID by CW (20 wpm) and RTTY (45 baud, 170 Hz shift) on a fixed,
settable frequency: `set stationid both|cw|fsk|lora` (default both) and `set idfreq <MHz>`
(default: the fixed channel, 914.9 MHz on 33cm, 433.7 MHz on 70cm). Sent every 9 minutes
while transmitting and 20 s after the last transmission, on the amateur bands only. Managers
announce the ID in their beacon so deputies don't take over while they're off the air. The
watchdog is 15 s and bench nodes keep sync for 25 s without a beacon, to ride out an ID.
Talks to 0.12.x.

**0.12.1:** follow-ups from a second (ChatGPT) review.
- Clock discipline: small sync errors (under 1 ms) are slewed in over 0.5 s instead of
  stepped, so network time never jumps; once locked, up to 2 readings in a row that are
  off by more than 1 ms are ignored as glitches before the clock steps. `status` shows the
  sync quality (acquiring, locked, holdover, lost, reference) and the number of steps.
  New host test `test/host/test_timebase.cpp`: 23 ppm crystal, PPS jitter, a 100 s PPS gap
  (126 us error at the end) and a glitch reading.
- Managed mode: a deputy that took over because it briefly lost the manager hands the net
  back and stays a member when it hears that manager again (no rejoin). Three new
  simulator scenarios: 20% packet loss, manager lost while N is growing, and a member
  returning after its slot was freed. All 10 scenarios pass over 60 random seeds.
- Voice: 3-minute time-out timer for a stuck PTT.
- Limits, for the record: up to 256 slots per frame (N), up to 254 node addresses, and the
  manager's directory holds 256 entries (it was 64 before 0.12.0).

**0.12.0:** fixes from Walter K6ATV's code review. All nodes must run 0.12.0 (bench sync moved).
- Managed mode: fixes the "several managers" bug. Managers whose beacons land in the same
  slot could never hear each other (the host simulator now models half duplex and
  reproduces it). A manager now skips about 1 beacon in 8 to listen, repeats its beacon in
  its own slot every 2nd frame, and a new net starts at a random S0 and position. Members
  stay with their manager unless the other one has a lower ID, and only take their own
  manager's directory. A full net grows N before it runs out of free slots (new nodes
  couldn't ask to join).
- Received beacons with N outside 2-256 are dropped (could overrun the slot map).
- Part 15.247: bench sync beacons follow the hop schedule; no fixed-channel transmit on
  915 (`hop off` or `time local` are receive only there); new nodes default to `time bench`.
- Part 97: station ID on its own timer (20 s after the last transmission, and every 9
  minutes during long text or voice), and `mycall` must look like a call sign.
- Timing: the clock learns the crystal's rate error, so GPS mode keeps slot timing through
  PPS gaps of up to 2 minutes (was 3 s); `status` shows it in ppm. A small backward time
  correction no longer repeats a slot. GPS time pairs PPS only with RMC sentences (no
  one-day jump at midnight UTC).
- Robustness: task watchdog (8 s) on the radio task and main loop; the hop key change is
  handed safely to the radio task; an overrunning TX is stopped before retuning; directory
  holds 256 entries.

**0.11.0:** more boards: Seeed XIAO ESP32-S3 + Wio-SX1262 (`xiao_s3_wio`) and an Ebyte E22-400M22S wired to an ESP32 DevKitC (`e22_400m_esp32`, 70cm Part 97 only). The LilyGO TTGO LoRa32 V2.1 was already supported (`lora32_v21`).

**0.10.0:** LilyGO T-Beam support: `tbeam` (SX1276, the usual 915 MHz T-Beam) and `tbeam_sx1262` builds, with the built-in GPS and PPS on their default pins. The firmware switches on the T-Beam's power chip (AXP192 on v1.0/1.1, AXP2101 on v1.2) so the radio and GPS get power. `upload_all` also finds boards with WCH CH9102/CH340 USB chips.

**0.9.0:** band setting with Part 97 amateur modes: `set band 915|33cm|70cm`, then `reboot`. 70cm hops over 10 channels, 433.1-434.9 MHz. On 33cm and 70cm the node refuses to transmit until `set mycall` holds your call sign, and it identifies by sending its call sign as plain ASCII (see Amateur bands below).

**0.8.0:** each node has its own call sign: `set mycall KD2ABC-7` (1-8 characters, replaces `set name`, which still works). Received lines, messages, voice, `stats`, `status` and the OLED show the sender's call sign. In static mode a node sends its call every 10 frames (and inside test packets) so the others learn it; in managed mode it goes through JOIN and the directory as names did. The net call (`set call`) still seeds the hop sequence and must match on all nodes. Packets still carry the 1-byte ID, so 0.8.0 talks to 0.7.x (older nodes show as `id N`).

**0.7.3:** two bench masters can now find each other: a master skips about 1 beacon in 8 (never two in a row) to listen, so the 0.7.2 lower-ID rule can kick in; bench nodes warn when they hear beacons from two different masters.

**0.7.2:** only one bench master: a bench master that hears another master with a lower ID switches itself to `time bench` (saved) and prints a notice; the lower ID keeps going and prints a warning. The `status` airtime label now shows the real largest packet (70 bytes).

**0.7.1:** slot timing pulse on GPIO19: the radio releases the S3's native USB pads (GPIO19/20) at startup, not only when audio starts, and the pulse is at least 100 us wide.

**0.7.0:** slot time T is now 140 ms (was 120) and voice packets can carry 64 bytes (70-byte packets, 126 ms on air), so Codec2 3200 works over the air: 8 frames (160 ms of audio) per 140 ms slot. Text messages are still 42 characters. **All nodes must run 0.7.0**, because older firmware uses 120 ms slots and won't line up.

**0.6.4:** `set codec 3200` for the `audio loop codec` test only (too fast for a slot; PTT on air refuses it).

**0.6.3:** voice quality checks: `audio micgain <dB>` (default +12 dB, saved) and `audio loop codec`, which runs the mic through Codec2 encode and decode locally with no radio while PTT is held.

**0.6.2:** PTT on GPIO20: release the S3 native-USB pad so the button press reaches the GPIO input.

**0.6.1:** audio task stack raised to 64 KB (Codec2 overflowed 24 KB); `audio` shows unused stack.

**0.6.0: Codec2 push-to-talk voice.** Hold PTT and talk; every node in the net plays
it. See "Voice" below. Host-tested with the real Codec2 library, not yet on hardware.

**0.5.1:** `audio gain` goes down to -40 dB, applies to the test tone too, and is saved (default -12 dB).

**0.5.0:** MAX98357A I2S amp output. The amp shares the mic's BCLK (GPIO4) and LRC (GPIO5); DIN on GPIO6. New `audio gain`. `audio mic left|right` no longer restarts the driver.

**0.4.8:** `stats` adds a per-type tx/rx count (text, test, time beacon, net beacon, join, dir, alive) to debug the net manager on the bench.

**0.4.7:** new `pinscan` command: watches the free GPIOs for 3 s and names the one the GPS TX is on. Many pinout cards online show the Heltec V2 (ESP32) labels, which don't match the V3.

**0.4.6:** Heltec V3 GPS input moved to GPIO1; GPS RX is left unwired. Slot debug moved to GPIO19.

**0.4.5:** the `gps` command names the GPS pins actually in use (it still said GPIO34/39 from the LilyGO board).

**0.4.4:** all external pins moved onto the GPIOs Heltec recommends for the V3 (1, 2, 4, 5, 6, 7, 19, 20, 47, 48). Audio out GPIO26 -> GPIO6, PTT GPIO33 -> GPIO20, mic WS back to GPIO5, slot debug -> GPIO1. GPIO26 and 33-38 are flash/SubSPI lines and are now refused by `set gps`.

**0.4.3:** `set gps` refuses GPIO43/44 (USB serial, the terminal) and the boot strapping pins; saved GPS pins on those revert to the defaults at boot. Slot debug output moved from GPIO6 to GPIO38 so GPIO5/6/7 are free for the GPS.

**0.4.2:** startup prints a boot trace (`boot: settings`, `boot: gps`, ...) so a hang shows where it stopped. Hold PRG through reset for safe mode, which skips GPS and audio setup.

**0.4.1:** mic WS moved from GPIO5 to GPIO34 so GPIO5 is free for the GPS, and GPS pins can be set with `set gps`.

**0.4.0:** guard time G = 5 ms, default net call **SF-HAB**, and an audio front end on
Heltec V3 (INMP441 mic, audio out on GPIO26, PTT on GPIO33). Audio is local only for
now: loopback, test tone and level meter to check the hardware. Codec2 voice over the
radio is the next step. A board that already has a call saved keeps it until you type
`set call SF-HAB`.

**Step 3 (0.3.0): net manager.** Steps 1 and 2 ran on a 3-node Heltec V3.2 bench (step 2: 0% loss with hopping, timing within 0.5 ms).
