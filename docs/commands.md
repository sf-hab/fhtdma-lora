# Terminal commands

[Back to the README](../README.md)

`help` on a node prints a shorter version. Defaults in brackets. `set name` is the same as `set mycall`.

```
-- Looking --
help                 command list
status               firmware, net, power, band, radio, time, hopping, texts, voice
set                  all current settings
who                  nodes on the net: call sign, address, slot, role, last heard, distance
                     (a member drops nodes the manager's directory no longer lists)
stats [reset]        per-node packet counts, loss, RSSI, time error; failed retunes; packets by type
gps                  GPS time, fix, satellites, PPS
pos                  my position and every position report heard
scan [all|reset]     channel survey: busy channels, other LoRa nets, hop set, blocks
survey on [s] [chan] drive survey: noise on every channel + GPS position as CSV, no TX [5 s]
survey off           end the drive survey (docs/noise-survey.md)
pinscan              find which GPIO a signal (e.g. GPS TX) is wired to
rejoin               drop this node's time and net and listen again (about 2 min at most),
                     joining the net it hears; for a board stuck on a net of its own
scout                listen on the acquisition channel now for one epoch (17 s) and list
                     other nets' time sources and how far their time is from ours
reboot

-- Talking --
text                 text mode: up to 200 chars per line, @KD2ABC hello for one node; exit leaves
set monitor on|off   also show @CALL texts addressed to other nodes [off]
test on|off          ping in every own slot (hop on) or every interval (hop off)
set retries <0-5>    resend an unacknowledged text up to n times [2]
set voice on|off     PTT sends Codec2 voice [on]
set codec <rate>     Codec2 2400, 1600 or 1200 [2400]

-- This node --
set mycall <CALL>    own call sign, 1-8 characters, unique on the net (needed on ham bands)
set id <0..N-1>      static mode only: node ID = slot, unique per node
set pos <lat> <lon> [alt]  fixed position for a node without GPS; set pos gps to undo
set posint <s>       position report at least every s seconds, 10-3600, 0 = off [120]
set posecho <how>    received reports print as line | csv | off [line]
set gps <rx> [tx] [pps]  GPS pins on the ESP32 (reboot to apply)
set powersave on|off tracker: radio sleeps in unneeded slots, CPU 80 MHz, OLED off,
                     GPS power save (not in time mode gps) [off]
set bridge on|off    node at a Pi bridge: $FHB lines on USB, no echo or prompt [off]
set ble on|off       Bluetooth LE terminal as FH-<mycall> for the phone page or a BLE serial
                     app; no pairing PIN; reboot to apply [off]
set lightsleep on|off with powersave: ESP32 light sleep in those slots; not in time mode
                     gps; waits 2 min after boot or typing [off]

-- Same on every node of a net --
set call <CALL>      net call sign: seeds the hops, keeps nets apart
set band <band>      915 (Part 15) | 33cm | 70cm (Part 97), reboot to apply [915]
set time <mode>      auto (GPS, else follow or be the time source) | gps | local (ham bands) [auto]
set netmode <mode>   managed | static [managed]
set n <2-256>        starting N if this node starts the net (static mode: N for all) [8]
set listen <s>       how long to listen for a manager before starting a net [20]
set hop on|off       TDMA + hopping, needs time auto or gps [on]
set sf 7|6|5         spreading factor; 6/5 SX1262 boards only, shorter range [7]
set bw 125|62.5      bandwidth kHz; 62.5 only at sf 5 (about 3 dB more range) [125]
set base70 <MHz>     70cm: first of the 10 channels, 420.0-448.2 [433.1]
set freq <MHz>|hop   ham bands: TDMA on one channel (the home channel), no hopping [hop]
set group <CALL>|off orthogonal nets: shared group call seeds the hops [off]
set netnum <0-9>     orthogonal nets: this net's number in the group [0]

-- Channels (manager decides for a managed net) --
set block <MHz>[-<MHz>]    leave a known transmitter's channels out of the hop set
set unblock <MHz>[-<MHz>]  put them back; set block clear removes all
set hopadapt on|off  skip channels the survey finds busy [on]
set hopbusy <pct>    busy in this % of quiet slots counts as busy, 5-90 [20]
set netmove on|off   fixed frequency: manager moves the net off a busy channel [on]
set lbt <dBm>|off    listen before talk: hold a packet if the channel is above this [-90]
set survey on|off    measure idle channels for scan [on]
set ch <0-126>       fixed channel (hop off, ham bands) and time acquisition channel [63]

-- Power and ID --
set power <dBm>      maximum TX power: 2..17 (SX1276/78) or -9..22 (SX1262) [2]
set apc on|off       adaptive TX power, never above set power [on]
set apcmargin <dB>   adaptive power: margin above sensitivity, 5-40 [15]
set stationid <how>  ham bands: both (CW + RTTY) | cw | fsk | lora [both]
set idfreq <MHz>     CW/RTTY ID frequency, or default (the fixed channel)
set interval <ms>    test ping interval when hop is off

-- Audio (Heltec V3) --
audio                mic level, PTT state, audio test status
audio loop on|off|ptt  mic to speaker: always, off, or only while PTT is held
audio loop codec     while PTT is held: mic -> Codec2 -> speaker, no radio
audio micgain <dB>   mic gain -10..30 dB [12]; aim for speech peaks near -12 dBFS
audio gain <dB>      output level -40..30 dB [-12]
audio tone on|off    1 kHz test tone on the audio output
audio meter on|off   print the mic level twice a second
audio mic left|right I2S channel for the mic (L/R to GND = left)
```

Settings are saved to flash when changed. Numbers must be whole numbers in range
(`set ch 5x` is refused rather than read as 5). Changing `call`, `netmode`, `time`
or `hop` makes the node rejoin the net. `set mycall` on the manager renames it in place;
on a member it rejoins so the manager can check the name. `set n` and `set id` only
cause a rejoin in static mode.
