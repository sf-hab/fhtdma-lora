# Noise survey (wardriving)

[Back to the README](../README.md)

Some places read every channel as busy. The drive survey shows where that happens and why.
Put a node with a GPS fix in the car and log its USB serial output while you drive. The log
is a CSV file with the noise on the band and the GPS position every few seconds, so you can
map the problem spots.

```
survey on              a summary row every 5 s
survey on 10           a summary row every 10 s (2 to 3600)
survey on 5 chan       a row for every channel every 5 s (127 rows each time on 915 / 33 cm)
survey                 is it running, how many rows so far
survey off             stop and go back on the net
```

While the survey runs the node **does not transmit** and is off its net: it leaves the slot
schedule, sweeps every channel of its band again and again, and drops any packets heard on
the way. On the ham bands it sends its station ID first if it transmitted since the last one.
`survey off` puts it back on the net (it rejoins like after a reboot). A survey does not
survive a reboot.

## How it measures

Each channel gets about 10 ms: 1 ms for the receiver to settle, then 16 RSSI readings
0.5 ms apart. A sweep of the 127 channels of 902-928 MHz takes about 1.5 s, so a 5 s row
holds about 3 sweeps. Per channel it keeps:

- **floor**: the quietest moment (the lowest median of a 10 ms look). The noise floor.
- **avg**: the average of all readings.
- **peak**: the strongest single reading.
- **busy %**: readings above the busy threshold (`set lbt`, or -90 dBm with LBT off), the
  same threshold `scan` uses.

On 915 and 33 cm it also looks just outside the band, the same way: the cell 850 downlink
(871.5, 881.5, 891.5 MHz) and paging (929.6, 930.6, 931.6 MHz). Those are strong
transmitters that can overload the receiver and make every channel look busy. The board's
antenna match and any filter cut these readings down, so read them as "strong here" or
"weak here", not as true levels. On 70 cm only the net's 10 frequencies are swept.

## The CSV

Every row starts with the same 8 columns; lines starting with `#` are notes, not data.

| Column | |
|---|---|
| uptime_s | seconds since boot, also without a GPS fix |
| utc | GPS time, e.g. 2026-12-11T20:43:53Z (empty without GPS time) |
| lat, lon | decimal degrees (empty without a fix) |
| alt_m, speed_kmh | from the GPS |
| sats | satellites in use |
| sweeps | full sweeps in this row |

Summary rows (`survey on`) go on with:

| Column | |
|---|---|
| floor_dbm | median of the channels' floors: the typical noise floor of the band |
| floor_min_dbm | the quietest channel's floor |
| floor_max_dbm | the noisiest channel's floor |
| avg_dbm | average over all channels |
| peak_dbm | strongest reading on any channel |
| busy_ch | channels busy at least half the time |
| channels | channels measured |
| busy_pct | busy readings over all channels |
| worst_mhz, worst_avg_dbm | the channel with the highest average |
| cell_dbm, paging_dbm | strongest reading in each out-of-band group (empty on 70 cm) |

Per-channel rows (`survey on 5 chan`) go on with `mhz, floor_dbm, avg_dbm, peak_dbm,
busy_pct`; the out-of-band probes come last, each with its own frequency.

## Saving the log

- **Phone page** (https://dcmk1mr2.github.io/fhtdma-web/): Commands > Survey starts and
  stops it and keeps the screen on; Log > Survey CSV saves just the CSV rows, ready to open.
- **PuTTY:** before opening the session, Session > Logging > "Printable output", pick a file
  name ending in .csv. Type `survey on`, drive, type `survey off`, close.
- **PlatformIO monitor:** `pio device monitor --filter log2file` writes a log file in the
  project folder.

Delete the lines starting with `#` (and anything else the node printed) before opening it as
CSV, or filter on rows with a number in the first column. Google My Maps, QGIS or a
spreadsheet can plot lat/lon coloured by floor_dbm or busy_ch.

## Reading it: real signals or overload?

- **A few channels high, the rest quiet** (floor_min low, worst_mhz high): real signals in
  the band, such as other LoRa users, RFID readers, smart meters. The adaptive hop set and
  `set block` deal with those.
- **Every channel raised together** (floor_min close to floor_dbm, busy_ch near all of
  them): either a wideband in-band source or the receiver is overloaded by a strong
  transmitter outside the band. High cell_dbm or paging_dbm at the same places points to
  overload.

To tell them apart, drive the same spot again with a **10 dB attenuator** between the antenna
and the board:

- the levels drop by about 10 dB: the signals are really in the band;
- they drop by much more than 10 dB (or to the bare noise floor): overload. A strong signal
  outside the band was making the receiver produce noise of its own, and the attenuator
  took it below the point where that happens. A **902-928 MHz bandpass filter** (cavity or
  SAW) in front of the board fixes it without losing range the way the attenuator does.

Readings near the board's own floor (around -110 to -120 dBm at 125 kHz) change little with
the attenuator; compare spots where the level was well above that.
