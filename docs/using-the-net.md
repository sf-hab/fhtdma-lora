# Using the net

[Back to the README](../README.md)

Voice, position reports, texts, busy channels and blocks, fixed-frequency nets, adaptive power, spreading factor and power save.

## Voice (Heltec V3)

Hold PTT and talk. The talker gets the floor: it sends a voice packet in every slot
except the net manager's beacon slot and the time beacon slots.
Everyone else stays off the air while voice is heard and plays it through the
MAX98357A. When PTT is released the talker flushes what's queued and normal traffic
resumes. If someone is already talking, PTT prints "Channel busy" and waits. A talker
that holds PTT for more than 3 minutes (a stuck button) gives up the floor until PTT is
released. If a talker vanishes mid-transmission, listeners free the floor after 0.4 s.

| Codec2 | Frame          | Per slot (120 ms)        | Notes |
|--------|----------------|--------------------------|-------|
| 2400   | 6 bytes, 20 ms | up to 8 frames, 48 bytes | default; good quality with good audio hardware set up right |
| 1600   | 8 bytes, 40 ms | up to 6 frames, 48 bytes | |
| 1200   | 6 bytes, 40 ms | up to 8 frames, 48 bytes | lower quality |

**Rate step-down.** A packet at 2400 carries up to 160 ms of audio, so 2400 keeps up
while the talker gets at least 3 slots in 4. In a very small managed net (N = 4 gives the
beacon every 4th slot) with time beacon slots it can't. At PTT the node works out its share
of slots and, if `set codec` can't keep up, talks at the next lower rate that can and
prints `! Codec2 2400 can't keep up with N=4 (72% of slots): using 1600 for now`. The
setting itself is kept, so 2400 comes back once N grows (N = 5 or more is enough).
Listeners follow the rate in the header.

**ACK window during long PTT holds.** While one node holds the floor, nobody else
would be able to send texts, acknowledgements or position reports. So the talker leaves one
slot in 32 (about every 3.8 s, the slot with `slot % 32 == 16`) to its normal owner, who
can send whatever it has queued there. It only does this when its codec still keeps up
without that slot; otherwise PTT prints `[TX voice, Codec2 2400, no ACK window]`.
Listeners work out the same thing from the talker's codec and N. Text retries are also held back while voice is on the air, so a text
sent during a long talk isn't given up before the window comes round.

Codec mode and frame count ride in the packet header's flags byte, so listeners
follow whatever the talker sends. Playback starts with about 210 ms buffered, so
mouth-to-ear delay is roughly 300-400 ms. The net manager doesn't free silent nodes'
slots while voice is active. Voice needs hop on and time sync (time auto or gps).

Commands: `set voice on|off`, `set codec 2400|1600|1200`, and `status` shows voice
counters (packets, lost, encode/decode time). `audio gain` sets playback volume.

### Getting good voice

Codec2 at 2400 bit/s, the default, gives good voice in the 120 ms slots, as
long as the audio hardware is good and the levels are right. Bad audio almost always comes
from the mic end, most often from overload.

1. **Set the mic level first.** `audio meter on` prints the mic level twice a second. Talk
   at your normal distance and voice, and adjust `audio micgain <dB>` (-10 to 30, default 12)
   until speech peaks sit around -12 dBFS. Peaks at or near 0 dBFS mean the mic is clipping.
2. **Watch for overload.** Codec2 models a clean voice; clipped or distorted input comes out
   garbled, much worse than a quiet signal does. Some mics overload easily (hot MEMS mics,
   mics with built-in gain or AGC). If the peaks hit 0 dBFS even at low gain, lower
   `audio micgain` further (it goes down to -10 dB), keep the mic a few centimetres from your
   mouth, speak across it rather than straight into it, or use a less sensitive mic.
3. **Listen through the codec before going on air.** `audio loop codec`, then hold PTT:
   your voice goes mic, Codec2, speaker without the radio, at the `set codec` rate. If it
   sounds good here, it will sound the same over the net.
4. **Set the speaker level** with `audio gain <dB>` (-40 to 30, default -12). Too much gain
   distorts in the amplifier, which sounds like a codec problem but isn't.

1600 and 1200 are for very small nets (see the step-down above) and poor links only.

Codec2 comes from https://github.com/meshtastic/ESP32_Codec2 (pinned in platformio.ini,
heltec_v3 env only). It downloads on the first build.

## Position reports

Every node with a GPS fix (or a fixed position from `set pos`) sends a position report
(packet type 9) in its own slot:

- at least every `set posint` seconds (default 120, 10-3600, 0 = off),
- sooner when it has moved 250 m, climbed or descended 150 m, or turned 30 degrees while
  going faster than 3 m/s (so a balloon or a car reports more often than a parked node),
- but not more than once per 15 s.

A report holds latitude, longitude, altitude, GPS time, speed, course, climb rate,
satellites, HDOP, a battery field (0 for now), the ESP32-S3 chip temperature and the call
sign (37 bytes, fits a 48-byte text-size packet). It counts as the keepalive in managed
mode and as LoRa station ID.

```
pos                       my position, then every report heard: distance, bearing, age, RSSI
who                       includes a distance column (managed mode)
set posint <s>            report interval (0 = off)
set posecho line|csv|off  print received reports as a line (default), a $POS CSV line, or not
set pos <lat> <lon> [alt] fixed position for a node without GPS (decimal degrees, metres)
set pos gps               use the GPS again
```

A received report prints like:

```
[POS W6MRR-2] 37.33180 -122.03120 alt 25 m, 0 km/h 000, climb +0.0 m/s, 1.2 km at 045 deg
```

and with `set posecho csv`:

```
$POS,call,addr,unix_time,lat,lon,alt_m,speed_kmh,course,climb_ms,sats,hdop,batt_mV,temp_C,rssi,snr,dist_km,bearing
```

## Text messages and acknowledgements

`text` enters text mode; each line you type (up to 200 characters) goes out in your next
own slot. Every node that hears it answers with an acknowledgement (packet type 10) in its
own slot, and after about two frames the terminal shows who heard it:

```
[me] net check, anyone on?
[heard by 3: KD2ABC, W6MRR-2, K6ATV] "net check, anyon..."
```

Start a line with `@` and the node's call sign to address one node, for example
`@KD2ABC meet at 5` (the call sign itself, not the word CALL). Only KD2ABC shows it and
acknowledges it. The other nodes receive it too (it's radio, and nothing is encrypted) but
don't print it; `set monitor on` shows them texts addressed to other nodes as well. The node won't send to its own call, or to the literal word
CALL, and lists the calls in the net instead. A call that isn't in the net gets a note but
still goes out, since a Pi bridge may know it on another net:

```
[delivered to KD2ABC] "@KD2ABC meet at..."
[not acknowledged by KD2ABC after 3 tries] "@KD2ABC meet at..."
```

**Other nets (with a [Pi bridge](https://github.com/dcmk1mr2/fhtdma-pi)):** `@CALL` also reaches a node on another
net joined by a bridge, `@ALL text` goes to every net, and `#NETB text` (or `#NETB,NETC text`)
goes to the nets with those net calls. `@` is always a call sign, `#` always a net call.

If nobody acknowledges a text (for a directed one: if the addressee doesn't), it is sent
again with the same sequence number, up to `set retries` more times (0-5, default 2).
Receivers show a repeated text once but acknowledge every copy, in case their first
acknowledgement was lost. Up to 13 acknowledgements share one packet, and they go before
position reports and keepalives in the slot. Up to 4 texts can wait for acknowledgement
at a time; `status` shows how many are waiting.

A line longer than 42 characters goes as up to 5 packets ("fragments") with the same
sequence number. The first goes in your own slot. In a managed net the manager hears it
and grants you the free positions of the next frame (byte 40 of its beacon names the one
node that may use them), so a 200-character text usually arrives within about two frames
instead of five. While a grant is active, nobody else sends JOIN or directory packets in
those positions, so there are no collisions; several long texts at once take turns frame by
frame. In static mode each fragment waits for your own slot (one per frame). The receiver
puts the fragments back together, shows the whole text once, and acknowledges it once;
if a fragment is lost the sender resends the whole text.

Every node of a net should run the same firmware version.

## Busy channels: survey and listen before talk

While hopping, every node measures each slot's channel three times (30, 75 and 105 ms into
the slot). Slots where it transmitted or heard its own net don't count; the rest show what
else is on the band: repeaters, other LoRa systems, other nets of ours. A packet from another
LoRa net marks its slot busy whatever its level. `scan` shows the result:

```
Channel survey: 18234 quiet slots measured on 127 channels, busy = above -90 dBm or another LoRa net heard
map 0         10        20        30  ...
    ......-....#.......+.........................
  ch      MHz   slots  busy%  other-net  avg dBm  peak dBm
  11  904.500     144   38.2          0    -84.1     -61.0
```

`scan all` lists every channel, `scan reset` starts over. Map: `.` under 1% busy, `-` under
5%, `+` under 20%, `#` 20% or more.

A second line counts the slots since boot: measured, not counted (this node sent, heard its own
net, or a retune failed) and no reading (the radio wasn't listening). When nothing has been
measured, `scan` says why: survey off, drive survey running, hopping off, `set time local`, no
time sync yet (see the `Time src:` line in `status`), or power save.

Listen before talk: about 1.5 ms into each slot it may send in, a node reads the channel
once more. If it is above `set lbt` (default -90 dBm), it stays quiet and keeps the packet
for its next slot (`scan` and `stats` count these). The manager's beacon, time beacons,
voice and station ID are sent regardless, so the net's timing doesn't depend on a quiet band.
`set lbt off` disables it, `set survey off` stops the measuring. To map where a band is busy
while driving around, see the drive survey in [noise-survey.md](noise-survey.md).

### Adaptive hop set (managed nets)

The manager looks at its survey every minute and skips channels that were busy in at least
`set hopbusy` percent of quiet slots (default 20%, at least 30 slots measured). The skipped
set rides in the beacons (9 extra bytes, a quarter of the set in each, so the whole set
takes four frames) and takes effect a few frames later at an epoch
boundary, so all members switch together; `scan` and `status` show it. Skipped channels get
a fresh look after 30 minutes. The time acquisition channel (`set ch`) is never skipped,
and 70 cm (10 frequencies) never adapts. `set hopadapt off` keeps all 127 channels.

How it stays inside Part 15.247:

- At most 31 channels are skipped, so at least 96 stay (the rule needs 50).
- Allowed channels keep their own slots. A skipped channel's slot goes to an allowed
  channel. Substitutes rotate so every allowed channel is used equally on average (within
  0.3% in the host test). Each channel gets at most one extra slot in any three epochs, and
  only where it doesn't already have 3 slots in a 20 s window (167 slots). So no channel is
  used more than 3 times in 20 s: 3 x 106 ms = 317 ms, under the 400 ms dwell limit even with
  voice.
  `test/host/test_hopseq.cpp` checks this over a million slots.
- A slot with no safe substitute stays silent. So does every skipped slot in the first two
  epochs (about 30 s) after a change. With all 31 channels skipped that is under 1% of slots
  in steady state, and none with up to about 20 skipped.

### Blocking known transmitters

To keep the net off the frequency of a known transmitter (a repeater, a pager, a link),
block it by hand:

```
set block 927.5            the channel(s) a 125 kHz signal at 927.5 MHz would overlap
set block 903.0-903.6      every channel overlapping that range
set unblock 903.4          put one back
set block clear            none blocked
set                        lists the blocked frequencies
```

To load a list, put one frequency or range per line in a text file and send it to every
board (see [Build and flash](../README.md#build-and-flash)):

```
# blocks.txt: known transmitters near the bench
927.5            # pager
903.0-903.6      # repeater link
915.8
```

`.\send_all.bat -File blocks.txt` (start with a `set block clear` line to replace the old list).

Or with a PowerShell loop, one `send_all` run per line:

```
Get-Content blocks.txt | ForEach-Object { .\send_all.ps1 "set block $_" }
```

This needs a file of bare frequencies or ranges only (no comments, blank lines or other
commands). Use `send_all.ps1` here: `send_all.bat` waits for a key press after every line.
`-File` is quicker, since it opens each board once for the whole list.

Blocks are saved. The manager leaves them out of the hop set, first, then adds busy
channels from the survey up to the same limit of 31 in all (at least 96 channels stay, the
915 rule needs 50). If the count doesn't split into three equal lanes, one or two more
channels are left out with them. Blocks spread to the whole net in the beacon like the
busy-channel set and take effect a few frames later; a member's own `set block` only counts
if it becomes manager, so set the same blocks on the manager and its deputies. In static
mode (no manager) every node applies its own blocks: set the same on all of them. Blocks
work with `set hopadapt off` too. The time acquisition channel (`set ch`) can't be blocked.

- **70cm:** blocking a frequency leaves out every logical channel on it; at most 2 of the 10
  frequencies can be blocked. See the 70cm example below.

#### 70cm (433 MHz) example: San Francisco Bay Area

The 10 hop channels are 433.1, 433.3 ... 434.9 MHz, each about 125 kHz wide. The NCPA
Northern California 70cm band plan
(https://ncpa.n0ary.org/assets/bandplan/overall_70_cm_band_plan.pdf) lists digital channels
at 433.05, 433.15 and 433.25 (100 kHz), 433.33 (60 kHz), 20 kHz channels from 433.37 to
433.59, and 434.85 and 434.95 (100 kHz). These overlap four of our channels:

| Hop channel | Overlaps |
|-------------|----------|
| 433.1 | 433.05, 433.15 |
| 433.3 | 433.25, 433.33 |
| 433.5 | 20 kHz channels 433.45-433.55 |
| 434.9 | 434.85, 434.95 |

433.7 MHz (the CW/RTTY ID frequency, also a hop channel) falls in a gap in that plan,
110 kHz above the 433.59 channel. Only 2 of the 10 frequencies can be blocked, so pick the
two that matter most locally. Run the net for a while and see which of the four `scan`
shows busy:

```
# blocks-bay70.txt: Bay Area 70cm, the two busiest of the four (check scan first)
set block clear
433.1
434.9
```

The other two stay in the hop set and get listen before talk: a node holds its packet when
the channel is busy. If that isn't enough, coordinate with NARCC (the Northern California
frequency coordinator) before regular use, move the whole plan with `set base70` (all nodes
must match), or run the net on one frequency with `set freq` (next section). Band plans differ by region, so check your own coordinator's plan; the
listing above is what that PDF showed in December 2026 and may change.
- **Orthogonal mode:** a blocked frequency is converted to this net's hop-code channel, and
  its slots stay silent instead of moving to another channel, so a net never lands on
  another net's channel. Each net loses about 1 slot in 127 per blocked channel. Set the
  same blocks on every net of the group: each net then avoids the transmitter.

Since allowed channels keep their slots, a node that hasn't heard the set yet still meets
the net in most slots and picks the set up from the next beacon.

## Fixed-frequency nets (ham bands)

On 70cm there are only 10 channels, too few for hopping to buy much. `set freq <MHz>` runs
the net's TDMA on one channel instead: every slot on the same frequency, same slots, same
manager, beacons, texts, positions and voice. It works on 33cm and 70cm (Part 97); on 915 the
net always hops (Part 15.247). `set freq hop` goes back to hopping.

```
set freq 433.7     fixed TDMA, home channel 433.7 MHz (on the 0.2 MHz channel grid)
set netmove on|off let the manager move the net to a quieter channel [on]
```

**Every node of the net needs the same `set freq`.** A fixed node and a hopping node don't
hear each other. `set group` (orthogonal nets) doesn't apply to a fixed net: keep nets apart
by giving them different home channels.

**Home channel.** The frequency you set is the net's home. A node starting up, or one that
has lost the net, listens there. While the net is on another channel, the manager still
sends a beacon on the home channel about every 5 seconds (in its own slot), and 1 time beacon
slot in 4 goes out there, so newcomers and lost nodes find the net and follow it.

**Monitoring.** In managed nets, a node uses slots that nobody owns to listen on the other
channels in turn (the manager in 1 such slot in 4, since it has more to do). The same
survey as `scan` (busy above `set lbt`, or another LoRa net heard) builds up for every
channel, not only the one in use. Members send their manager a short report of the busiest
channels once a minute. `status` shows the channel in use, the busy share of each channel,
the moves so far and how many slots went to monitoring:

```
Fixed:     TDMA on 433.500 MHz (home 433.700), net moves on, 1 move
           busy %: 433.100=0 433.300=2 433.500=[0] 433.700=61 ...
Monitor:   1873 slots on other channels
```

**Net moves.** Once a minute the manager checks the channel in use. If it (or a member's
report of it) is busy in at least `set hopbusy` percent of slots (default 20), or you blocked
it with `set block`, the manager picks the quietest unblocked channel that is busy at most
half that much and has been measured enough. It announces the move in its beacons with the
slot it happens in, about 4 frames ahead, and the whole net switches in that slot; `status`
and the terminal show `* Manager moves the net to ...` and `* Net now on ...`. After a move
the manager waits 10 minutes before moving again, unless you block the channel by hand.
`set netmove off` keeps the net on the home channel (or wherever it is) for good.

**Fallbacks.** A deputy taking over keeps the net on its current channel. A node that missed
a move loses the net, goes back to the home channel, and finds the net again through a home
beacon. If such a node has started a net of its own on the home channel in the meantime, it
gives way as soon as it hears the moved net's manager. Static mode (`set netmode static`)
has no manager, so it stays on the home channel without monitoring or moves.

## Adaptive TX power

The spreading factor stays SF7: at SF8 a 48-byte packet takes about 175 ms and doesn't fit
a 120 ms slot, and 250 kHz bandwidth would break the 50-channel rule of Part 15.247. So the
"adaptive data rate" part that fits is power. Every node tells the power it sends with
(in keepalives, position reports, test pings, acknowledgements and the manager's beacon).
From that and the signal it receives, each node estimates the path loss to every node of
its net and sends with just enough power for the farthest one to receive it at sensitivity
(-123 dBm at SF7) plus `set apcmargin` (default 15 dB). It never exceeds `set power`, goes
up at once when a far node shows up, and comes down 2 dB per 30 s. Nodes not heard for 10
minutes are forgotten; with nobody to measure it uses `set power`. On the amateur bands this
is also the "minimum power necessary" of 97.313. `status` shows the power in use and which
node sets it. CW/RTTY station ID always goes at `set power`.


### Faster spreading factor for close nets

`set sf 6` or `set sf 5` makes every packet shorter on air. The 120 ms slot plan stays the
same, so the gain is less airtime, less dwell and less battery, not more throughput:

| SF | 48-byte text | 57-byte voice or beacon | sensitivity | range vs SF7 |
|----|--------------|---------------|-------------|--------------|
| 7 (default) | 96 ms | 106 ms | -123 dBm | |
| 6 | 53 ms | 61 ms | about -120 dBm | about 70% |
| 5 | 32 ms | 35 ms | about -117 dBm | about 50% |

Every node of a net must use the same SF, since a node on another SF hears nothing. So
set it on each node, like the net call. SF6 and SF5 work on SX1262 boards only (Heltec V3,
T-Beam SX1262, XIAO Wio, E22). The SX1276 needs a fixed-length header mode for SF6, so
SX1276 boards stay on SF7 and can't join such a net. `status` shows the margin each SF
would have to the farthest node at full power:

```
Speed:     margin at full power to the farthest node: SF7 +18 dB (now) SF6 +15 dB SF5 +12 dB
```

Aim for at least 15 dB before switching. Adaptive power uses the sensitivity of the SF in use.

**62.5 kHz bandwidth at SF5.** `set bw 62.5` (after `set sf 5`) halves the
bandwidth: about 3 dB more sensitivity (about -120 dBm, close to SF6) and a narrower
signal, at twice the airtime of SF5/125 (text about 63 ms, voice about 71 ms, still well
inside the 120 ms slot). It is accepted only at SF5: at SF6 a voice packet would take
about 121 ms and no longer fit the slot. `set sf 6` or `7` puts the bandwidth back to 125.
As with SF, every node of the net must use the same bandwidth. SX1262 boards only.
`set bw 125` returns to the default.

## Power save for balloon and tracker nodes

`set powersave on` is for a node that mostly sends position reports and rarely talks:

- **Radio:** in slots where it has nothing to send, the radio goes to standby instead of
  listening (SX1262 about 0.6 mA instead of about 5 mA, SX1276 1.6 instead of about 11 mA).
  It still listens to the manager's beacon (position 0) and time beacon slots, so it stays
  in time and in the net. It also hears every slot of one frame in 8 (positions, the
  directory, power reports) and every slot for two frames after it sends a text, for the
  acknowledgements. A manager, or a node still joining, always listens. `status` shows the
  share of slots slept (about three quarters in a net of 8).
- **CPU:** 80 MHz instead of 240, and the main loop pauses 4 ms per pass so the idle task can
  run. The CPU change only applies with `set voice off`, since Codec2 needs the speed.
- **Display:** the OLED is switched off.

- **GPS:** the u-blox receiver is put into its own power save mode (UBX-CFG-RXM,
  lpMode 1), which cycles its tracking engine and draws a fraction of the current. This
  needs the ESP32 TX pin wired to the GPS RX (`set gps <rx> <tx>`; the T-Beam has it), and
  is skipped in `set time gps`, where the clock depends on a steady PPS. The setting isn't
  stored in the GPS, so the node sends it again every 10 minutes and turns it back off when
  power save is switched off. `status` shows whether it is on.
- **Light sleep (opt in):** `set lightsleep on` lets the whole ESP32 sleep in the slots
  where the radio is in standby, waking 4 ms before the next slot. The clock keeps running
  from the chip's RTC oscillator during sleep, so time from beacons may need its slewing to absorb
  a little drift. Rules:
  - not in `set time gps` (the PPS edge has to be timed by a running CPU), not with voice on,
    not while anyone talks;
  - not in the first 2 minutes after boot, nor within 2 minutes of anything typed on the
    terminal. On ESP32-S3 boards the USB terminal may stop answering while the chip sleeps:
    reboot and type `set lightsleep off` within 2 minutes;
  - GPS sentences that arrive while the chip sleeps are lost, so positions update mainly in
    the frames the node listens to.
  `status` shows the share of time spent in light sleep. Both GPS power save and light
  sleep are untested on hardware so far: measure the current before relying on them.

Position reports, adaptive power and the station ID work as usual. Texts sent to a sleeping
node still arrive if they are retried in a frame it listens to. For a node you talk to
often, leave power save off.
