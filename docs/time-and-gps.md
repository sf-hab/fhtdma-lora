# Time, GPS and a bench test

[Back to the README](../README.md)

Every node of a net needs the same time to within a millisecond or so, because slots
(T = 120 ms, guard G = 5 ms) and the hop sequence are computed from it.

## Time modes

| `set time` | Time comes from | Use |
|------------|-----------------|-----|
| `auto` (default) | own GPS (PPS) when locked, else the best time beacon heard, else this node becomes the source | almost always |
| `gps` | own GPS (PPS) only; no time beacons | nodes that must never follow another node's clock |
| `local` | own crystal, no sync and no slots | single-channel tests on the amateur bands only |

**How `auto` chooses.** Nodes rank time sources: a node on its own GPS beats a
free-running one, and between two of the same kind the lower permanent ID wins.

- A node with a GPS fix and steady PPS uses its own GPS, which gives UTC. If no better GPS
  source is heard, it sends time beacons, so nodes without GPS can follow it. At start it
  still listens for `set listen` seconds first, so it joins a net that is already running
  (and then hands it over to UTC, below) instead of starting a second one.
- A node without GPS follows the best source whose beacons it hears.
- A node without GPS that hears no source after start becomes the time source itself,
  running on its own crystal (free-running). It listens `set listen` (default 20 s) plus
  5 epochs, about 96 s, first: a running net reaches the acquisition channel only once an
  epoch (15.24 s), and GPS boards started at the same time begin beaconing only after
  `set listen`. A net with no GPS at all therefore takes about 1.5 minutes to start.
- A free-running source that hears a better source gives way and follows it.
- If the source goes quiet for 25 s, its followers keep their time (holdover). After a
  random wait of up to 15 s, one of them takes over as the source with that same time,
  so the net carries on. A GPS source that goes quiet is replaced by another GPS node of
  the net, which starts sending time beacons after the same 25 s; followers without GPS
  hold its time for up to 10 minutes meanwhile and follow only a GPS source, so a node
  without GPS never splits a GPS net onto free-running time. The node sending the net's
  time beacons doesn't scout (unless it is a manager alone).
- The net moves from free-running time to UTC by a GPS handover, so it doesn't matter
  that nodes came up before any GPS locked:
  - a node that gets its own GPS fix sends UTC in two time beacons in its own slots, and
    the free-running source passes that on in its next 3 time beacons, so nodes out of
    range of the GPS node step too;
  - if the free-running source itself gets the fix, it sends UTC in its next 4 time
    beacons, then switches.

  This is one time step: every node rejoins the net once (about half a minute).

`status` shows the choice on the `Time src:` line: following which node, own GPS (and
whether it sends the beacons), or time source (free-running). The `Time mode:` line shows
sync quality (acquiring, locked, holdover, reference), the last correction and the
learned crystal error.

**Time beacons** go out every 32nd slot (3.84 s) on that slot's hop channel, and once per
127-slot epoch (15.2 s) in the slot whose hop channel is the acquisition channel
(`set ch`, default 63), where nodes without time listen. A new node syncs within about
15 s, and the beacons follow the hop schedule like everything else (equal channel use,
Part 15.247). A source skips about 1 beacon in 8 to listen for another source. In `gps`
mode there are no beacon slots.

**Two nets that started apart join up.** Two groups that came up on different time (say
two time sources started before they heard each other) never hear each other on the slot
schedule, so `who` shows a different net on each group. While a net runs on free-running
time, its members (or a manager with nobody else on its net) now and then leave the slot
schedule for one epoch (about 17 s, every 2 to 5 minutes) and listen on the acquisition
channel, where every time source sends a beacon once per epoch. A node that finds a better
source there (GPS beats free-running, then the lower ID) announces it in 3 beacons in its
own slots, its time source passes that on, and the whole net steps to the other net's time
and joins it: one rejoin, about half a minute. A scouting member only misses its own slots.
The `Time src:` line in `status` counts scouts and nets joined.

**GPS boards a few seconds apart.** A u-blox GPS reports UTC with a built-in leap-second
count until it has received the current one from the satellites, which can take up to
12.5 minutes after a cold start. Until then its time is a few whole seconds ahead (3 s on
a NEO-6M), so two GPS boards can end up on different schedules and form two nets. For 25
minutes after a node gets GPS time, its net scouts as well, and after that its members
still scout every 10 to 20 minutes, since a board can drop out and come back on other
time at any point. A manager with nobody else on its net scouts every 2 to 5 minutes,
whatever its time. Each scout prints the other time sources it heard and how far their
time is from this net's (`* Scout heard time source ...`). A node on its own GPS that
hears another GPS source 2 or more whole seconds earlier takes those seconds off its GPS
time and rejoins (`* GPS time here is 3 s ahead ...`); when its own GPS later gets the leap-second
count and jumps back, the correction is dropped again without another step. A member
whose GPS source is the one ahead announces the earlier source, and the source corrects.
Exactly 1 s apart is never corrected: a u-blox's built-in leap-second count is at least
2 s out of date, so 1 s means one board paired its PPS edge with the wrong NMEA
sentence. Each board now drops a pairing that disagrees with the one before it, and
`gps` shows how far the net's time is from that board's own GPS, its leap-second fix and
how many pairings it dropped (`Net:` line).
A node that joined a GPS-timed net and then gets its own GPS fix moves to its own GPS
time only if it agrees with the net's. If its GPS is whole seconds ahead it takes those
seconds off first; any other difference keeps it on the net's time
(`* This node's GPS time is ... s from the net's: staying on the net's time`).
A manager steps down for a manager with a lower ID only after hearing it twice, a whole
number of its frames apart, so a manager on other time heard by chance doesn't break up
a working net.

**Limits.**
- Free-running time isn't UTC, so two nets on free-running time aren't aligned with each
  other. That is fine for independent nets. Orthogonal nets (`set group`) need GPS, or
  one source heard by all of them.
- Time reaches only nodes that hear the source directly. A node out of range of every
  source starts a time source of its own, and with it a separate net (it joins up again
  once the nets are in range, see above).
- A tracker with `set powersave on` runs its GPS in power save mode, so it follows the
  net's time instead of using its own PPS.

**915 band: no fixed-channel transmit.** With `hop off` or `time local` a node only listens
on the 915 band, since a single channel isn't a hopping system under Part 15.247.
Fixed-channel tests still work on 33cm and 70cm.

## Bench test

1. Flash every board and keep the defaults (`set time auto`). Use the same `set call` on all.
2. Give each board its own call sign: `set mycall KD2ABC`, `set mycall W6MRR-2`, ...
3. Reset all boards. Within about 25 s one of them becomes the time source and one of
   them prints "starting the net as manager" (often the same board, but it needn't be).
   The others print "Net: joining" and then "Net: member".
4. `who` on any board lists the net with names, addresses, slots, manager and deputies.
   `status` shows this node's role, address, N, slot position and time source.
5. `text` on any board: messages show up as `[KD2ABC] hello` on the others.
6. `test on` everywhere, then `stats`: loss should be near 0. `stats` also counts failed
   retunes (`retune:` line), which should stay at 0.
7. Failover: unplug the manager. Within about 3 frames (3 s at N = 8), deputy 1 prints
   "taking over as manager" and traffic carries on. About 30 frames later the old
   manager's slot is freed. Plug it back in and it rejoins as a member.
8. Time failover: unplug the time source. About 25 to 40 s later another node prints
   "this node is the net's time source" and the net keeps running without rejoining.
9. Growth: with N = 4 (`set n 4` on the board that will start the net), a fourth
   member makes the manager grow N to 8.

**Scope check (optional):** each board pulses a spare GPIO at every slot start
(high while retuning, at least 100 us). Heltec V3: GPIO19, LilyGO V2.1: GPIO12,
Heltec V2: GPIO13, T-Beam: GPIO25, XIAO: GPIO2, E22 DevKitC: GPIO25.
On two boards the pulses should line up within about 1 ms.

Keep power at 2 dBm and boards a metre or more apart so receivers don't saturate.

## GPS time

The node pairs each PPS edge with the NMEA RMC sentence that follows it, giving UTC in
microseconds. `gps` shows whether data, a fix and PPS pulses are coming in. PPS only
pulses once the receiver has a fix (on the NEO-6M the module's LED blinks with it), and
`auto` uses a node's own GPS after 3 steady pulses. The clock is slewed towards each
edge and learns the crystal's error, so it keeps slot timing through PPS gaps of up to
2 minutes.

## GPS noise that prevents a fix

GPS signals arrive at about -130 dBm, far below the noise floor, so a small amount of
local noise near 1575.42 MHz is enough to stop a receiver getting a fix, or make it lose
satellites. On these boards the usual sources are:

- **The ESP32 and its flash and PSRAM clocks**, whose harmonics land in the GPS band. A
  ceramic patch antenna lying on or next to the board hears them directly.
- **The OLED**, whose charge pump and I2C bus radiate wideband noise.
- **USB**: the cable, a hub, a laptop or a cheap phone charger, all noisy near 1.5 GHz.
- **Switching regulators** and buck converters, including the ones on some breakouts and
  power banks.
- **LoRa transmit**: at 915 MHz the transmitter can overload (desense) the GPS front end
  while it sends, and its second harmonic is not far from the GPS band. The 120 ms
  bursts are short, but at full power a nearby GPS can lose lock or take longer to get it.

**How to check.** Compare the satellite count and signal levels with and without the
suspect:

1. `gps` with everything running: note `Sats` and whether there is a fix.
2. Move the GPS module and antenna 20 to 30 cm away from the board on longer wires, and
   watch `gps` for a few minutes. Much better means noise from the board or its OLED.
3. Run the board from a battery instead of USB, and watch again.
4. `set power -9` (SX1262) or `set power 2`, or `set hop off` on 915 so it stops
   transmitting, and compare.
5. If you can read the receiver's signal levels (u-center on the GPS serial port shows
   C/N0 per satellite), a drop of more than a few dB when the board or radio is on means
   noise. Healthy signals are 35 to 50 dB-Hz with a clear sky view.

**Fixes, roughly in order of effect.**
- **Separation:** keep the GPS antenna at least 10 cm from the ESP32 board, the OLED
  and the LoRa antenna, and point the patch at the sky. Mount it on top of the enclosure
  with the electronics below it.
- **Ground plane:** a ceramic patch needs a metal plane under it, about 50 x 50 mm (a
  piece of copper-clad board or tin plate, connected to GND). It also shields the patch
  from the electronics underneath.
- **Active external antenna:** an active antenna (28 dB LNA) on a short cable, away
  from the board, raises the GPS signal well above the local noise. This is the best fix
  indoors or in a crowded enclosure.
- **Ferrites and short leads:** clip-on ferrites on the USB cable and on long GPS wires,
  twisted pair or short wires between the GPS module and the board, and a 100 nF plus
  10 uF capacitor across the GPS module's supply pins.
- **Shielding:** a small metal can or copper tape (grounded) over the ESP32 module side
  of the board, with the GPS antenna outside it.
- **Clean power:** a linear regulator or a good battery for the GPS module rather than a
  switching supply. Keep laptop chargers and USB hubs away from the GPS antenna.
- **LoRa antenna:** keep it at least 20 to 30 cm from the GPS antenna, at right angles to
  it, and use only as much power as the net needs (adaptive power does this by default).

A shared GPS for a bench (one receiver at a window, its PPS and NMEA lines buffered to
every node) avoids the problem entirely for indoor testing.
