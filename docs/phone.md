# Phone terminal

[Back to the README](../README.md)

`web/phone.html` is a one-file web page that talks to a node over a USB cable or
Bluetooth from Chrome on an Android phone (or Chrome/Edge on a PC). It is laid out for a narrow
screen: big buttons instead of typing commands, a parsed node list, a text box, and a
log you can save.

## What you need

- An Android phone with USB host (OTG): nearly all current phones. A USB-C to USB-C
  cable, or an OTG adapter for a USB-A cable.
- Chrome on the phone.
- Or, without a cable: Bluetooth on the phone and `set ble on` on the node (below).
- The page opened over **https** (USB and Bluetooth are refused on plain http). See
  "Opening the page" below.

## Connecting

1. Plug the board into the phone. If Android offers to open another app for the
   device, say no (and close any serial terminal app: only one app can have the port).
2. Tap **Connect**, then **USB cable**, pick the board in Chrome's list and allow it.
3. The status line shows the USB chip and the node's mode (command or text mode).

The page sets 115200 baud and leaves DTR and RTS off, so connecting does not reset
the board. Chips it drives: CP210x (Heltec V3, most LilyGO boards), CH340, and CDC-ACM
(CH9102, ESP32-S3 native USB such as the XIAO). On a PC, choose **Web Serial port**:
Windows keeps the CP210x for its own driver, which Web Serial uses.

**Demo node** tries the page without a board.

## Bluetooth

The node can also offer its terminal over Bluetooth LE, so the phone needs no cable
and the board can sit in a box or on a mast.

1. Once, over USB (this page, PuTTY or `send_all.bat`): `set ble on`, then `reboot`.
   On this page: Commands > **Bluetooth** does both. The setting is saved.
2. On the phone, turn Bluetooth on. Tap **Connect**, then **Bluetooth**, and pick
   **FH-<mycall>** (for example FH-W6MRR-9) in Chrome's list. No pairing, no PIN.

Everything works as over USB: the same output goes to USB and Bluetooth, and you can
type on either. One phone at a time; the node advertises again when it disconnects.
`status` shows the Bluetooth line (connected or advertising, MTU, bytes dropped).

- Range is a room or two, more in the open.
- Anyone in range with a BLE app can connect and type commands: there is no PIN (no
  authentication in this project for now). Turn it off with `set ble off` + reboot
  where that matters.
- Bluetooth keeps the ESP32 from light sleep (`set lightsleep`) and draws a few mA
  more; leave it off on trackers running on batteries.
- The node uses the Nordic UART Service, so BLE serial apps (Serial Bluetooth
  Terminal, nRF Toolbox UART) work with it too.

## Tabs

| Tab | What it does |
|---|---|
| Texts | Texts heard on the net and your own, with the delivery result (`heard by`, `delivered to`, `not acknowledged`). Pick a call in the **All** list, or tap a node on the Nodes tab, to send an `@CALL` direct text. Up to 200 characters. |
| Nodes | The `who` list: call, slot, role, seconds since heard, distance. **Refresh every 30 s** keeps it current. GPS card from `gps`. |
| Commands | Buttons for `who`, `gps`, `status`, `pos`, `stats`, `scan`, `set`, `audio`, `help`; text mode, `test on/off`, `set monitor on/off`, `stats reset`, `scan all`, survey, reboot, Bluetooth on/off; a box for any other command. The reply shows under the buttons. |
| Log | Everything the node printed, with phone times. **Save** writes a .txt file to Downloads, **Copy** puts it on the clipboard, **Screen on** keeps the phone awake during a test. |

You don't have to enter text mode to send: the page enters text mode, sends the text
and leaves again. Command buttons leave text mode first, since in text mode every line
is sent as a text. Received texts show in either mode.

## Opening the page

Open **https://sf-hab.github.io/fhtdma-web/** in Chrome on the phone. It's served by
GitHub Pages from the public repository github.com/sf-hab/fhtdma-web, whose
`index.html` is a copy of `web/phone.html`. After changing `web/phone.html` here, copy
it over that `index.html` and push; Pages republishes it in about a minute.

USB and Bluetooth access need an https page, so opening the file from the phone's storage won't
work. On a PC, Chrome also allows `http://localhost` (`python -m http.server` in `web/`).

Chrome on Android only got Web Serial recently (Chrome 148, and only on phones that
expose serial ports), so the page uses WebUSB on the phone, which every Android Chrome
has.
