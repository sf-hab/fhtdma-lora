#pragma once
#include <Arduino.h>

// Text messages with acknowledgement and retry (PKT_TEXT + PKT_ACK).
//
// Sending: a text goes out in our next own slot. Nodes that hear it answer
// with an ACK in their own slot. A text starting with "@CALL " is directed:
// only the node whose call sign is CALL acknowledges it (everyone still sees
// it). Without an acknowledgement the text is sent again with the same
// sequence number, up to `set retries` more times (broadcast: only when no
// node at all acknowledged it). The terminal then shows who heard it.
//
// Receiving: a repeated text (same source and sequence number) is shown once
// but acknowledged every time, since our first ACK may have been lost.
//
// Long texts (up to MSG_TEXT_MAX = 200 characters) go as up to 5 TEXT
// fragments of 42 characters with the same sequence number; header flags =
// fragment index << 4 | fragment count (0 = a single-packet text). The first
// goes in our own slot; the manager then grants us the free positions of the
// next frames (beacon byte 40), so the rest follow quickly. The receiver puts
// them back together and acknowledges the whole text once.
//
// ACK payload: 1-13 entries of 3 bytes: original source address (uint8),
// original sequence number (uint16 LE). Several texts are acknowledged in one
// packet. Nodes older than 0.15 ignore ACKs.
namespace msg {

static const int ACK_MAX_ENTRIES = 13;
static const int MAX_PENDING = 4;  // texts waiting for acknowledgement
static const int MAX_FRAGS = 5;    // MSG_TEXT_MAX / PKT_TEXT_MAX, rounded up

// Main task. Queues the text (cut to MSG_TEXT_MAX) and tracks it.
// Returns false if the radio queue is full or MAX_PENDING texts are waiting.
// tag != 0: report the outcome to the done hook (bridge) instead of only the terminal.
bool send(const char* text, const char*& why, uint32_t tag = 0);
// "@CALL ..." for another node (not us, not @ALL): hidden unless `set monitor on`.
bool forSomeoneElse(const char* text);

// Bridge hooks. Done: a tagged text finished (heard = acknowledgements; heardList =
// comma-separated calls, or the addressee of a directed text). Proxy: also
// acknowledge "@CALL" texts for which it returns true (calls behind a bridge).
void setDoneHook(void (*fn)(uint32_t tag, int heard, const char* heardList));
void setProxyHook(bool (*fn)(const char* call));

// Main task (radio::loop delivers packets there).
// A received TEXT packet (flags from its header). Returns true when a complete
// text is ready in out and is new, so it should be shown.
bool onText(uint8_t src, uint16_t seq, uint8_t flags, const uint8_t* p, size_t plen, char* out, size_t outMax);
void onAck(uint8_t src, const uint8_t* p, size_t plen);

// Radio task, from the slot filler: an ACK payload when one is waiting.
size_t takeAck(uint8_t* buf, size_t max);

// Radio task: a packet of this type and sequence number just went on the air.
void onTxStart(uint8_t type, uint16_t seq, uint8_t flags);

void loop();  // main loop: retries, results, unslotted ACKs

int pendingCount();
void printStatus(Print& out);

}  // namespace msg
