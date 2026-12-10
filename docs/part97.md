# Amateur bands (Part 97)

[Back to the README](../README.md)

Ham band use, station ID, orthogonal nets and capacity.

`set band 33cm` or `set band 70cm`, then `reboot`. All nodes in a net must use the same band.
`set band 915` returns to Part 15.

| Band | Rules | Channels |
|------|-------|----------|
| 915 (default) | FCC Part 15.247 frequency hopping, no licence | 127 × 200 kHz, 902.3-927.5 MHz |
| 33cm | Part 97 amateur, licence needed | same 127 channels |
| 70cm | Part 97 amateur, licence needed | 10 × 200 kHz, 433.1-434.9 MHz by default, movable with `set base70` (logical channel k uses k mod 10) |

**Station ID.** Each node's `mycall` is its station ID. On a ham band the radio refuses to
transmit until `mycall` holds something that looks like a call sign (e.g. W6MRR, KD2ABC-7;
the default `N-XXXX` doesn't count).

By default (`set stationid both`) the node identifies in the clear on a **fixed, predictable
frequency**: `DE <mycall>` in CW at 20 wpm, then in RTTY (45 baud, 170 Hz shift, ITA2,
readable with fldigi or any RTTY decoder on an SDR). It does this every 9 minutes while it
keeps transmitting, and 20 s after its last transmission. A node in a net transmits keepalives
and beacons, so expect an ID about every 9 minutes per node.

| Setting | ID |
|---------|----|
| `set stationid both` (default) | CW, then RTTY |
| `set stationid cw` | CW only (about 4-6 s) |
| `set stationid fsk` | RTTY only (about 3 s) |
| `set stationid lora` | call sign in a LoRa ALIVE packet only (no fixed-frequency ID) |

The ID frequency is the fixed channel unless you set one: **914.9 MHz on 33cm and 433.7 MHz
on 70cm** by default (channel 63), or `set idfreq <MHz>` (inside the band; `set idfreq default`
to go back). `status` shows the ID mode, frequency and how many IDs went out. The ID takes
the node off the slot schedule for up to about 10 s. A net manager first flags it in its beacon
so its deputies wait instead of taking over. The ID is never sent on the 915 band (Part 15).

The call sign also rides in LoRa packets: 8 bytes of ASCII in ALIVE packets (header byte 0
type 7) and in bytes 8-15 of test packets (LoRa SF7, 125 kHz, CR 4/5, explicit header, CRC
on, sync word 0x12).

**Things the firmware doesn't check, so you should:**
- **Hardware:** 70cm needs the 433/470 MHz version of the board and a 70 cm antenna. A
  915 MHz board's RF filter and matching block most of a 433 MHz signal.
- **Power:** the SX1262 tops out around 22 dBm (160 mW), well under the 10 W PEP
  spread-spectrum limit (97.313(j)).
- **70cm sharing:** amateurs are secondary to federal radar in 420-450 MHz. Near some
  military radar sites (PAVE PAWS and others listed in 97.313(f)) power is capped at 50 W
  EIRP, and 420-430 MHz is closed north of Line A. The 433-435 MHz plan used here stays
  clear of the 432-433 weak-signal and 435-438 satellite segments, but check your local
  band plan and coordinator; some areas use 433-435 MHz for links or ATV.
- **Voice:** a talker holding PTT for more than 10 minutes would go 10 minutes without an
  ID; release PTT at least that often.
- **No encryption** is used, as Part 97 requires.

## Independent and orthogonal nets under Part 97

Part 97 doesn't say how separate nets coordinate their hopping, so both are allowed on
33cm and 70cm: independent nets (each net's hop sequence seeded from its own net call, the
firmware default) and orthogonal nets (nets sharing one seed, offset 12 channels apart so
they never share a channel). Orthogonal mode is set with `set group` and `set netnum` (below). The spread spectrum rules (47 CFR 97.305 for which bands
allow SS, 97.311 for the conditions) are what apply. As we read them:

- **Public documentation:** the technical characteristics, including how the hop sequence
  is generated, must be documented publicly. This README, `src/hopseq.h` and the design doc
  do that (SHA-256 of the net call, SipHash, a Fisher-Yates shuffle per 127-slot epoch, the
  adaptive skip mask sent in the beacon) once the repository or a copy of them is public.
- **Power:** at most 10 W PEP. These boards top out at 22 dBm (160 mW); adaptive power
  (`set apc on`, the default) keeps each node at the least power that reaches its net.
- **Station ID:** every station identifies with its own call sign (97.119): `set mycall`,
  plus the CW/RTTY ID on a fixed frequency every 9 minutes and at the end.
- **No encryption** (97.113): packets are plain and the format is documented.
- **No harmful interference:** SS stations must not cause it and must accept it.

Band cautions:

- **70cm:** the 10 channels at 433.1-434.9 MHz sit near satellite and weak-signal segments
  in some band plans. Check your local band plan or frequency coordinator, and move the plan
  if needed with `set base70 <MHz>`: the frequency of the first of the 10 channels,
  420.0-448.2 MHz, so that all 10 (1.8 MHz in all) stay inside 420-450. Every node of the
  net must use the same base, like the net call. The default station ID frequency moves with
  it (0.6 MHz above the base, 433.7 MHz by default) unless `set idfreq` is set. With only
  10 channels, a net on one frequency may suit 70cm better: `set freq <MHz>` runs TDMA on
  one channel, and the manager moves the net to a quieter one when it gets busy (see
  Fixed-frequency nets in [using-the-net.md](using-the-net.md)).
- **33cm:** amateurs are secondary to federal radiolocation and to ISM devices in 902-928
  MHz, and Part 15 users (including other nets of this firmware on `band 915`) share it.

Check the current rule text at ecfr.gov (47 CFR Part 97) before relying on this summary.

## Orthogonal nets: `set group` and `set netnum`

Up to 10 nets in one area can hop from one shared group call and never land on the same
channel: net k uses the group's channel plus 12 x k (nets at least 12 channels apart).
On every node of each net:

```
set call <NETCALL>     still each net's own call: keeps the nets' packets apart
set group <GROUPCALL>  the same on every node of every net in the group
set netnum <0-9>       the same on every node of one net, different for each net
set group off          back to independent hopping from the net call
```

All nets of a group must share one time source (GPS, or one bench master heard by all),
otherwise their slots drift apart and the channel offset no longer protects them. Orthogonal
mode works on 915 and 33cm (127 channels). On 70cm (10 channels) the group is ignored. The
adaptive hop set is off in orthogonal mode, since a substitute channel could land on another
net's channel; listen before talk and the channel survey still work. `status` shows the group.

## How many nodes and nets

Part 97 sets no limit on the number of nodes or nets. The limits come from the firmware
and the band:

- **Per net:** up to 255 nodes. Each node gets one slot per frame, and a frame is N x 120 ms,
  so 100 nodes means a 12 s frame (each node can send every 12 s) and 255 nodes a 31 s frame.
- **Orthogonal nets (915 / 33cm):** up to 10 nets per area with no collisions between them,
  so about 1,000 nodes at 100 per net, or about 2,500 at the 255 maximum.
- **Independent nets:** no fixed limit. Two independent nets land on the same channel in
  about 1 slot in 127, so each extra net nearby adds a little loss. With 10 busy nets in
  range, a packet collides about 7% of the time (1 - (126/127)^9); with light traffic it is
  far less, since an empty slot can't collide.
- **70cm:** only 10 channels, so only a few nets per area, and no orthogonal mode.
