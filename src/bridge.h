#pragma once
#include <Arduino.h>

// Bridge mode (set bridge on): the node talks to a Raspberry Pi bridge program
// over USB serial in checksummed $FHB lines (bridgeframe.h), next to the normal
// terminal output, which the Pi ignores. Typed characters are not echoed and
// there is no prompt while it is on.
//
// Node -> Pi
//   $FHB,HELLO,<fw>,<mycall>,<netcall>,<band>     on start, on WHO, every 30 s
//   $FHB,DIR,<call>,<call>,...                    nodes on the net (same times)
//   $FHB,TXT,<from>,<seq>,<rssi>,<text>           a new text heard on the net
//   $FHB,POS,<call>,<lat>,<lon>,<alt m>,<rssi>,<snr>   a position report heard
//   $FHB,SENT,<id>,OK|ERR[,<why>]                 answer to SEND
//   $FHB,DONE,<id>,<heard>[,<call>...]            acknowledgements for a SEND
// Pi -> node
//   $FHB,SEND,<id>,<text>         send text into the net (id 1-999999999)
//   $FHB,REMOTE[,<call>...]       calls reached through the bridge (up to 32):
//                                 the node acknowledges @CALL texts for them
//   $FHB,WHO                      send HELLO and DIR now
namespace bridge {

static const int MAX_REMOTE = 32;

void begin();
void loop();
bool enabled();
void onLine(const char* line);  // terminal: a line starting with $FHB
void onText(const char* from, uint16_t seq, float rssi, const char* text);
void onPos(const char* call, double lat, double lon, double altM, float rssi, float snr);
bool isRemote(const char* call);
void printStatus(Print& out);

}  // namespace bridge
