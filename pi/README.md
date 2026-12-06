# Raspberry Pi bridge (high node steps 1 to 3)

[Back to the README](../README.md)

A Pi at a high site joins nets together. Each LoRa node plugged into the Pi by USB
is one net; Pis talk to each other over any IP link (Ethernet now, 5.8 GHz later).
This covers the first three steps of the high node plan:

1. **Bridge mode in the node firmware** (0.25): `set bridge on` makes the node
   talk checksummed `$FHB` lines to the Pi.
2. **The bridge program on one Pi** (`fhbridge.py`): logs everything its nodes hear,
   keeps the call-sign directory, routes between nets on the same Pi.
3. **Two or more Pis linked by Ethernet**: UDP between known peers (no central
   server), message IDs and hop counts against duplicates and loops, `@CALL` and
   `@ALL` across nets, `#NET` texts to named nets, delivery reports.

Steps 4 to 6 (5.8 GHz radios, hardening for a remote site, the first real site) come later.

## What users see

| Typed on a node in net A | What happens |
|---|---|
| `@KD2ABC are you there?` (KD2ABC is on net B) | The bridge node on net A acknowledges it at once (`[delivered to KD2ABC]`). Net B shows `@KD2ABC <W6MRR@NETA> are you there?`. When KD2ABC's node acknowledges, net A gets `@W6MRR [KD2ABC got it on NETB]` (or `did not answer`). |
| `@ALL net check` | Every other net shows `<W6MRR@NETA> net check`. |
| `#NETB status at 5` | Net NETB shows `<W6MRR@NETA> status at 5`; net A then gets `@W6MRR [NETB: heard by 3]`. Several nets: `#NETB,NETC status at 5` (commas, no spaces). An unknown net gets `[bridge: net NETX not found]`. `#ALL` is the same as `@ALL`. |
| `@NOBODY hi` (call not known anywhere) | `@W6MRR [bridge: NOBODY not found]`, at most once per 10 min per sender and call. |
| `@N0XYZ hi` (N0XYZ on the same net) | Nothing extra: the radio already delivered it. |
| a plain text without `@` or `#` | Stays in its own net. |

`@` is always a person's call sign and `#` always a net call (what `set call` holds on that
net's nodes), so the two never get mixed up, even when a net call looks like a call sign.
A `#` text is an ordinary broadcast in its own net (everyone there sees it too); only
texts, never voice, cross between nets.

Position reports are logged to `positions.csv` but not passed between nets yet.
Voice is never bridged (slot timing doesn't line up between nets).

## Step 1: the node

1. Flash firmware 0.25.0 or later on the node that will sit at the Pi. Set it up like
   any node of its net (`set call`, `set band`, `set time`, `set mycall`: give it its own
   call sign, for example `W6MRR-10`). Check it joins the net (`status`, `who`).
2. Plug it into the Pi by USB. The bridge program sends `set bridge on` itself, so you
   don't have to. In bridge mode the terminal stops echoing what you type and shows no
   prompt; `set bridge off` (typed blind, then Enter) returns to normal. `status` shows
   a Bridge line with frame counters.
3. One node per net. A Pi with two nodes on two nets already bridges them (step 2).

The protocol is in `src/bridge.h`; `src/bridgeframe.h` has the checksum (NMEA style XOR).

## Step 2: one Pi on the bench

Any Pi with USB works; a **Pi 4 (2 GB)** is the recommended one for a site.

1. Install **Raspberry Pi OS Lite** (64-bit) with Raspberry Pi Imager. In the Imager's
   settings set the host name (say `hill1`), user `pi`, your WiFi or use Ethernet, and
   turn on SSH.
2. Log in (`ssh pi@hill1.local`) and install:
   ```
   sudo apt update
   sudo apt install -y git python3-serial
   git clone https://github.com/dcmk1mr2/fhtdma-lora.git   # private repo: use a token, or copy the folder with scp
   ```
3. Find the node's port. Use the stable by-id name so it survives replugging:
   ```
   ls -l /dev/serial/by-id/
   ```
   Boards with a USB-serial chip (Heltec, most T-Beams) show as `usb-Silicon_Labs_CP210x_...`
   or `usb-1a86_..._CH9102...`; the XIAO ESP32-S3 as `usb-Espressif_...`.
4. Run it by hand first:
   ```
   python3 ~/fhtdma-lora/pi/fhbridge.py --node /dev/serial/by-id/usb-Silicon_Labs_... --name HILL1 -v
   ```
   Every 60 s it prints the nodes and the remote calls it knows. Logs go to
   `~/fhbridge-logs/` (`fhbridge-YYYY-MM-DD.log` with every frame, and `positions.csv`).
5. With a second node on another net plugged into the same Pi, add a second `--node`:
   texts with `@CALL` now cross between the two nets.
6. To start it at boot, edit `pi/fhbridge.service` (port, name, peers) and:
   ```
   sudo cp ~/fhtdma-lora/pi/fhbridge.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now fhbridge
   journalctl -u fhbridge -f        # watch it
   ```
   If the user isn't `pi`, change `User=` and the paths. The user needs to be in the
   `dialout` group for the serial port (`sudo usermod -aG dialout $USER`, then log in again).

## Step 3: two Pis on Ethernet

Two Pis, each with a node on its own net (two bench nets with different `set call`).
Put both Pis on the same Ethernet switch (or a crossover cable with fixed addresses).

```
# Pi 1 (192.168.1.10)
python3 fhbridge.py --node /dev/serial/by-id/... --name HILL1 --listen 0.0.0.0:4790 --peer 192.168.1.20:4790
# Pi 2 (192.168.1.20)
python3 fhbridge.py --node /dev/serial/by-id/... --name HILL2 --listen 0.0.0.0:4790 --peer 192.168.1.10:4790
```

- Each Pi lists the others with `--peer host:port` (repeat for more). Messages from
  addresses that aren't peers are ignored. UDP port 4790 must be open between them.
- Every 30 s each Pi sends its peers the calls it can reach. Calls learned from one peer
  are passed on to the others (at most 4 Pis away), never back to where they came from.
  A call not heard of for 2 minutes is dropped. A ring of Pis works: duplicates are
  dropped by message ID.
- Test: on net A type `@<call on net B> hello`; net B shows it and net A gets the
  delivery report a few seconds later. Then `@ALL hello`.
- Each Pi's `--name` must be unique; it is part of every message ID.

## Testing without radios

`python3 pi/test_bridge.py` runs the bridge against simulated nodes and real UDP on
127.0.0.1: two Pis, a ring of three, and one Pi with two nets (11 checks, a few
seconds). `test/host/test_bridgeframe.cpp` checks the firmware side of the frame format
against the same vectors.

## Notes

- **Part 97:** on a ham band the bridge node transmits texts typed on other nets, so
  the bridge is a station relaying third-party traffic between nets. Every net it links
  should be one whose users are licensed, and the bridge node's own call sign IDs it as
  usual. Linking a Part 15 net (`band 915`) to a Part 97 net is not covered here; keep
  such nets apart.
- No encryption or authentication (project decision): anyone who can reach UDP port 4790
  from a peer's address can inject messages. Keep the backbone on a private network.
- The bridge node acknowledges up to 32 remote calls (nearest first). With more, texts
  to the rest still go through but the sender sees `[not acknowledged]` until the
  delivery report arrives.
