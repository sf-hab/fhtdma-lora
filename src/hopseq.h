#pragma once
#include <stdint.h>
#include <stddef.h>

// Callsign-seeded hop sequence (design doc section 2).
//
//   K      = first 16 bytes of SHA-256(upper-case net call sign)
//   e      = floor(s / 127)   hop epoch, s = absolute slot number
//   P(K,e) = Fisher-Yates shuffle of 0..126; the random source is
//            SipHash-2-4 keyed with K over the 8-byte message
//            (e as uint32 LE, step counter as uint32 LE)
//   ch(s)  = (P(K,e)[s mod 127] + 12 * net) mod 127
//
// Every channel is used exactly once per epoch, and every node with the same
// call sign and time computes the same channel with no coordination.
//
// Adaptive hop set (0.19, Part 15.247(h)): the net manager may skip up to
// MAX_SKIP busy channels (at least 96 stay). Allowed channels keep their own
// slots, so a node that hasn't heard the set yet still meets the net in most
// slots. A slot whose channel is skipped takes an allowed channel instead:
// in epoch e only channels of lane e mod 3 (index in the allowed list mod 3)
// are used, each at most once, rotating for equal use; so a channel gets at
// most one extra slot in any three epochs (a 20 s window spans at most three),
// and only where the window around it holds at most 2 of its own slots. So no
// channel is used more than 3 times in any 20 s (3 x 106 ms < 400 ms). A
// skipped slot with no safe substitute, and every skipped slot in the first
// two epochs after a mask change, is silent (txAllowed() = false).
namespace hopseq {

static const int M = 127;          // channels
static const int NET_SPACING = 12; // channels between nets in orth mode
static const int MAX_SKIP = 31;    // keeps at least 96 channels: 32 per lane (see above)

void setKey(const uint8_t key[16]);
void keyFromCall(const char* call, uint8_t key[16]);  // needs SHA-256 (ESP32 or host)

uint64_t siphash24(const uint8_t key[16], const uint8_t* msg, size_t len);
void permutation(const uint8_t key[16], uint32_t epoch, uint8_t out[M]);

// Channel for absolute slot s and net number (0 in indep mode).
uint8_t channel(int64_t slot, uint8_t net = 0);

// Skip mask (bit c of mask[c / 8] = channel c skipped), in effect from
// fromSlot on; the mask set before stays in effect until then. nowSlot lets
// a pending mask become current. Refused: more than MAX_SKIP bits, or a count
// leaving allowed channels not a multiple of 3 (use 1, 4, 7 ... 31): equal lanes.
// The mask takes effect at the first epoch boundary at or after fromSlot.
// substitute = false: skipped slots stay silent instead of moving to another
// channel (orthogonal nets, where a substitute could hit another net); any count.
bool setSkip(const uint8_t mask[16], int64_t fromSlot, int64_t nowSlot, bool substitute = true);
bool txAllowed(int64_t slot);  // false: skipped slot without a safe substitute, stay silent
int skipCount(const uint8_t mask[16]);

}  // namespace hopseq
