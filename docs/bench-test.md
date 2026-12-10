# Bench test and GPS time

[Back to the README](../README.md)

1. Flash every board. Keep `set call` the same on all, one board `set time benchmaster`
   and the rest `set time bench`.
2. Give each board its own call sign: `set mycall KD2ABC`, `set mycall W6MRR-2`, ...
3. Reset all boards. Within about 25 s one of them prints "starting the net as manager",
   and the others print "Net: joining" and then "Net: member".
4. `who` on any board lists the net with names, addresses, slots, manager and deputies.
   `status` shows this node's role, address, N and slot position.
5. `text` on any board: messages show up as `[KD2ABC] hello` on the others.
6. `test on` everywhere, then `stats`: loss should be near 0.
7. Failover: unplug the manager. Within about 3 frames (3 s at N = 8), deputy 1 prints
   "taking over as manager" and traffic carries on. About 30 frames later the old
   manager's slot is freed. Plug it back in and it rejoins as a member.
8. Growth: with N = 4 (`set n 4` on the board that will start the net), a fourth
   member makes the manager grow N to 8.

The bench time master and the net manager don't have to be the same board.

**Bench sync slots:** in bench time mode the master sends its time beacon every
32nd slot (3.84 s) on that slot's hop channel, and once per 127-slot epoch (15.2 s)
in the slot whose hop channel is the fixed channel (`set ch`, default 63), where
unsynced nodes listen. So a new node syncs within about 18 s, and the beacons follow
the hop schedule like everything else (equal channel use, Part 15.247). The master
skips about 1 sync beacon in 8 to listen for a second master. Keep exactly one
`benchmaster`; bench nodes warn if they hear two. GPS mode has no sync slots and hops on
every slot.

**915 band: no fixed-channel transmit.** With `hop off` or `time local` a node only
listens on the 915 band, since a single channel isn't a hopping system under Part
15.247. Fixed-channel tests still work on 33cm and 70cm. New nodes start in `time bench`.

**Scope check (optional):** each board pulses a spare GPIO at every slot start
(high while retuning, at least 100 us). Heltec V3: GPIO19, LilyGO V2.1: GPIO12,
Heltec V2: GPIO13, T-Beam: GPIO25, XIAO: GPIO2, E22 DevKitC: GPIO25.
On two boards the pulses should line up within about 1 ms.

Keep power at 2 dBm and boards a metre or more apart so receivers don't saturate.

## GPS time

`set time gps` pairs each PPS edge with the NMEA time sentence that follows it,
giving UTC in microseconds. `gps` shows whether data, a fix and PPS pulses are
coming in. The design doc mentions UBX NAV-TIMEGPS; NMEA is used for now because
it works with the NEO-6M default config.
