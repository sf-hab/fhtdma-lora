# Phone terminal

[Back to the README](../README.md)

`web/phone.html` is a one-file web page that talks to a node over a USB cable from
Chrome on an Android phone (or Chrome/Edge on a PC). It is laid out for a narrow
screen: big buttons instead of typing commands, a parsed node list, a text box, and a
log you can save.

## What you need

- An Android phone with USB host (OTG): nearly all current phones. A USB-C to USB-C
  cable, or an OTG adapter for a USB-A cable.
- Chrome on the phone.
- The page opened over **https** (USB access is refused on plain http). See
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

## Tabs

| Tab | What it does |
|---|---|
| Texts | Texts heard on the net and your own, with the delivery result (`heard by`, `delivered to`, `not acknowledged`). Pick a call in the **All** list, or tap a node on the Nodes tab, to send an `@CALL` direct text. Up to 200 characters. |
| Nodes | The `who` list: call, slot, role, seconds since heard, distance. **Refresh every 30 s** keeps it current. GPS card from `gps`. |
| Commands | Buttons for `who`, `gps`, `status`, `pos`, `stats`, `scan`, `set`, `audio`, `help`; text mode, `test on/off`, `set monitor on/off`, `stats reset`, `scan all`, reboot; a box for any other command. The reply shows under the buttons. |
| Log | Everything the node printed, with phone times. **Save** writes a .txt file to Downloads, **Copy** puts it on the clipboard, **Screen on** keeps the phone awake during a test. |

You don't have to enter text mode to send: the page enters text mode, sends the text
and leaves again. Command buttons leave text mode first, since in text mode every line
is sent as a text. Received texts show in either mode.

## Opening the page

The page needs an https address. Ways to get one:

- **GitHub Pages.** The workflow in `.github/workflows/pages.yml` publishes the `web/`
  folder when it changes on `main`. Turn it on once in the repository's
  Settings > Pages > Source: GitHub Actions. GitHub Pages on a private repository
  needs a paid GitHub plan; on a free plan, put `phone.html` in a public repository
  instead (the page holds no settings or secrets).
- **From a PC on the bench** for a quick try: Chrome treats `http://localhost` as
  secure, so `python -m http.server` in `web/` works for Chrome on that PC, not
  for the phone.

Chrome on Android only got Web Serial recently (Chrome 148, and only on phones that
expose serial ports), so the page uses WebUSB on the phone, which every Android Chrome
has.
